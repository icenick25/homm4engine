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

#include "game_combat.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "adv_actor_model.h"
#include "adv_object_model.h"
#include "audio.h"
#include "audio_manager.h"
#include "combat_ai.h"
#include "combat_armies.h"
#include "combat_battlefield.h"
#include "combat_effects.h"
#include "combat_melee.h"
#include "combat_sim.h"
#include "combat_obstacles.h"
#include "combat_siege.h"
#include "combat_sounds.h"
#include "combat_turns.h"
#include "configuration.h"
#include "cursor.h"
#include "game_adventuremap.h"
#include "game_artifact_effects.h"
#include "game_assets.h"
#include "game_charm.h"
#include "game_enemy_runs.h"
#include "game_mainmenu.h"
#include "game_scrollbar.h"
#include "game_townscreen.h"
#include "game_spells.h"
#include "game_town.h"
#include "game_window_layer.h"
#include "h4d_file.h"
#include "image.h"
#include "image_tool.h"
#include "localevent.h"
#include "resource_id.h"
#include "video_player.h"
#include "screen.h"
#include "ui_text.h"

namespace
{
    std::string lowerCase( std::string text )
    {
        std::transform( text.begin(), text.end(), text.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        return text;
    }

    // The images of a "layers.*" resource by their lower-cased names, in file order.
    std::vector<std::pair<std::string, engine4heroes::Sprite>> loadNamedLayers( const std::string & resource )
    {
        const std::vector<uint8_t> data = Assets::getRawResource( resource );
        if ( data.empty() )
            return {};
        std::vector<std::string> names;
        std::vector<engine4heroes::Sprite> images = File::getImages( resource, data, &names );
        std::vector<std::pair<std::string, engine4heroes::Sprite>> layers;
        for ( size_t i = 0; i < images.size(); ++i )
            layers.emplace_back( i < names.size() ? lowerCase( names[i] ) : std::string{}, std::move( images[i] ) );
        return layers;
    }

    // A layout image that only marks an area (the button places, the text boxes, the battlefield's
    // "battle_scene"): entirely black, or a bare coloured outline on its 2 px rim (the 1024 layout's
    // purple Health_Text / Spell_Points_Text). The original never draws these (UI.md, "region markers").
    bool isRegionMarker( const engine4heroes::Sprite & piece )
    {
        const uint32_t * pixels = piece.image();
        const int32_t width = piece.width();
        const int32_t height = piece.height();
        bool anyOpaque = false;
        bool allDark = true;
        bool rimOnly = width >= 8 && height >= 8;
        for ( int32_t y = 0; y < height; ++y ) {
            for ( int32_t x = 0; x < width; ++x ) {
                const uint32_t pixel = pixels[static_cast<size_t>( y ) * static_cast<size_t>( width ) + static_cast<size_t>( x )];
                if ( ( pixel >> 24 ) == 0 )
                    continue;
                anyOpaque = true;
                if ( ( pixel & 0xFFu ) >= 16 || ( ( pixel >> 8 ) & 0xFFu ) >= 16 || ( ( pixel >> 16 ) & 0xFFu ) >= 16 )
                    allDark = false;
                if ( x >= 2 && y >= 2 && x < width - 2 && y < height - 2 )
                    rimOnly = false;
            }
            if ( !allDark && !rimOnly )
                return false;
        }
        return anyOpaque && ( allDark || rimOnly );
    }

    // The panel's buttons as heroes4.exe's combat window makes them (FUN_0062EC60, COMBAT.md 7): the
    // layout marker they stand on and their art, "layers.button.combat.<art>.h4d" (Released /
    // Highlighted / Pressed / Disabled, 79x55), its top left on the marker's top left. The "melee"
    // place holds one of five mode buttons - melee, strike and return, shoot, move, cast - by the
    // active creature's mode; until there is one (C5) it shows melee.
    struct PanelButtonInfo
    {
        const char * marker;
        const char * art;
    };
    constexpr std::array<PanelButtonInfo, 8> panelButtons{ { { "cast_spell", "cast_spell" },
                                                             { "defend", "defend" },
                                                             { "wait", "wait" },
                                                             { "melee", "melee" },
                                                             { "auto_attack", "auto" },
                                                             { "combat_options", "options" },
                                                             { "retreat", "retreat" },
                                                             { "surrender", "surrender" } } };

    struct PanelButton
    {
        std::string marker;
        engine4heroes::Rect area;
        std::map<std::string, engine4heroes::Sprite> looks; // released / highlighted / pressed / disabled
        // C8d: the melee place's five mode buttons (FUN_0062EC60: +0x120 shoot, +0x124 strike and return, +0x128 melee,
        // +0x12C cast spell, +0x130 move - the modes 0-4), one shown at a time (FUN_00631F90).
        std::array<std::map<std::string, engine4heroes::Sprite>, 5> modeLooks;
    };

    struct CombatLayout
    {
        int32_t width{ 0 }; // 800, 1024 or 1280
        std::vector<engine4heroes::Sprite> art; // drawn as they are, Background first
        engine4heroes::Rect battlefield{ 0, 0, 0, 0 }; // "battle_scene"
        std::vector<PanelButton> buttons;
        // C8: every layer's place by its lower-cased name (the creature panel's markers: creature_icon, health_text,
        // spell_points_text, shots_text, action_text), and the panel's pieces it shows and hides (FUN_00631940): the
        // three stat icons and the ring round the creature's picture.
        std::map<std::string, engine4heroes::Rect> places;
        std::vector<std::pair<std::string, engine4heroes::Sprite>> statIcons;
        engine4heroes::Sprite ring;
    };

    // heroes4.exe picks "layers.combat.0800 / 1024 / 1280" by the screen width (FUN_0062B6A0); the
    // engine's logical screen is one of those sizes, so the largest that fits is the one.
    CombatLayout loadCombatLayout( const int32_t screenWidth )
    {
        CombatLayout layout;
        for ( const char * name : { "layers.combat.1280.h4d", "layers.combat.1024.h4d", "layers.combat.0800.h4d" } ) {
            const int32_t width = std::atoi( std::string( name ).substr( 14, 4 ).c_str() );
            if ( width > screenWidth )
                continue;
            std::vector<std::pair<std::string, engine4heroes::Sprite>> layers = loadNamedLayers( name );
            if ( layers.empty() )
                continue;
            layout.width = width;
            for ( auto & [pieceName, sprite] : layers ) {
                layout.places[pieceName] = { sprite.x(), sprite.y(), sprite.width(), sprite.height() };
                if ( pieceName == "battle_scene" ) {
                    layout.battlefield = { sprite.x(), sprite.y(), sprite.width(), sprite.height() };
                    continue;
                }
                const auto button = std::find_if( panelButtons.begin(), panelButtons.end(), [&pieceName]( const PanelButtonInfo & b ) { return pieceName == b.marker; } );
                if ( button != panelButtons.end() ) {
                    PanelButton panelButton{ pieceName, { sprite.x(), sprite.y(), 0, 0 }, {} };
                    for ( auto & [look, art] : loadNamedLayers( std::string( "layers.button.combat." ) + button->art + ".h4d" ) )
                        panelButton.looks[look] = std::move( art );
                    if ( pieceName == "melee" ) {
                        static constexpr std::array<const char *, 5> modeArt{ "shoot", "strike_and_return", "melee", "cast_spell", "move" };
                        for ( size_t mode = 0; mode < modeArt.size(); ++mode )
                            for ( auto & [look, art] : loadNamedLayers( std::string( "layers.button.combat." ) + modeArt[mode] + ".h4d" ) )
                                panelButton.modeLooks[mode][look] = std::move( art );
                    }
                    if ( const auto released = panelButton.looks.find( "released" ); released != panelButton.looks.end() ) {
                        panelButton.area.width = released->second.width();
                        panelButton.area.height = released->second.height();
                    }
                    layout.buttons.push_back( std::move( panelButton ) );
                    continue;
                }
                if ( sprite.empty() || isRegionMarker( sprite ) )
                    continue;
                if ( pieceName == "health_icon" || pieceName == "spell_points_icon" || pieceName == "shots_icon" ) {
                    layout.statIcons.emplace_back( pieceName, std::move( sprite ) );
                    continue;
                }
                if ( pieceName == "ring_released" ) {
                    layout.ring = std::move( sprite );
                    continue;
                }
                if ( pieceName == "background" )
                    layout.art.insert( layout.art.begin(), std::move( sprite ) );
                else
                    layout.art.push_back( std::move( sprite ) );
            }
            break;
        }
        return layout;
    }

    // A creature's 52 px picture (layers.icons.creatures.52 by keyword, else by name): heroes4.exe's creature picture
    // takes the 52 px set for a window lower than 82 px (FUN_00656B10), as every combat layout's creature_icon is.
    const engine4heroes::Sprite * creaturePicture( const int32_t creature )
    {
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> icons = loadNamedLayers( "layers.icons.creatures.52.h4d" );
        const std::string keyword = lowerCase( AdvActor::creatureKeyword( creature ) );
        const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( creature );
        const std::string name = info != nullptr ? lowerCase( info->name ) : std::string();
        for ( const std::string & wanted : { keyword, name } )
            for ( const auto & [iconName, icon] : icons )
                if ( !wanted.empty() && iconName == wanted && !icon.empty() )
                    return &icon;
        return nullptr;
    }

    // A creature's 82 px picture (layers.icons.creatures.82), for the results dialog's portrait of an army without a hero.
    const engine4heroes::Sprite * creaturePicture82( const int32_t creature )
    {
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> icons = loadNamedLayers( "layers.icons.creatures.82.h4d" );
        const std::string keyword = lowerCase( AdvActor::creatureKeyword( creature ) );
        const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( creature );
        const std::string name = info != nullptr ? lowerCase( info->name ) : std::string();
        for ( const std::string & wanted : { keyword, name } )
            for ( const auto & [iconName, icon] : icons )
                if ( !wanted.empty() && iconName == wanted && !icon.empty() )
                    return &icon;
        return nullptr;
    }

    // C8d: heroes4.exe's scroll menu (t_scroll_menu: FUN_00838100 builds it, FUN_00838630 adds an item, FUN_008390D0 shows
    // it; COMBAT.md 16e) on layers.dialog.scroll_menu: the top_bar, then the items - text in prose_antique.20 (font 0x14),
    // black, centred across text_size's 125 px, each its wrapped height + 12 - over the body (left, background, right tiled
    // down), the parchment and bottom_border closing it; it unrolls 40 px a 20 ms tick with the "frame NNN" curls. The
    // hovered item: white on a filled bar. Returns the chosen item's index, -1 when dismissed. `anchor`: the button.
    int32_t showScrollMenu( const std::vector<std::string> & items, const engine4heroes::Rect & anchor, const std::string & previewPath = {} )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> pieces = loadNamedLayers( "layers.dialog.scroll_menu.h4d" );
        const auto find = [&]( const std::string & name ) -> const engine4heroes::Sprite * {
            for ( const auto & [pieceName, sprite] : pieces )
                if ( pieceName == name && !sprite.empty() )
                    return &sprite;
            return nullptr;
        };
        const engine4heroes::Sprite * topBar = find( "top_bar" );
        const engine4heroes::Sprite * textSize = find( "text_size" );
        const engine4heroes::Sprite * left = find( "left" );
        const engine4heroes::Sprite * right = find( "right" );
        const engine4heroes::Sprite * background = find( "background" );
        const engine4heroes::Sprite * parchment = find( "parchment" );
        const engine4heroes::Sprite * bottom = find( "bottom_border" );
        const engine4heroes::Sprite * bottomSize = find( "bottom_border_size" );
        if ( topBar == nullptr || textSize == nullptr || left == nullptr || right == nullptr || background == nullptr || bottom == nullptr || bottomSize == nullptr
             || items.empty() )
            return -1;
        std::vector<const engine4heroes::Sprite *> curls;
        for ( int32_t i = 10; i >= 1; --i ) {
            char name[16];
            std::snprintf( name, sizeof( name ), "frame %03d", i );
            if ( const engine4heroes::Sprite * curl = find( name ) )
                curls.push_back( curl );
        }
        const engine4heroes::FontType font{ engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY };
        std::vector<engine4heroes::Rect> rows; // relative to the menu
        int32_t end = textSize->y();
        for ( const std::string & item : items ) {
            const int32_t height = engine4heroes::Text{ item, font }.height( textSize->width() ) + 12;
            rows.push_back( { textSize->x(), end, textSize->width(), height } );
            end += height;
        }
        const int32_t totalHeight = end + bottomSize->height();
        // 🟡 Its place: the main menu's scroll menu convention (left of the button, its rows level with it), kept on the screen.
        const int32_t menuX = std::clamp( anchor.x - topBar->width() + 18, 0, std::max( 0, display.width() - topBar->width() ) );
        const int32_t menuY = std::clamp( anchor.y - 80, 0, std::max( 0, display.height() - totalHeight ) );
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );

        const auto drawMenu = [&]( const int32_t visibleEnd, const int32_t hovered ) {
            engine4heroes::Copy( under, display );
            const int32_t bodyTop = background->y();
            for ( int32_t y = bodyTop; y < visibleEnd; y += background->height() ) {
                const int32_t h = std::min( background->height(), visibleEnd - y );
                for ( const engine4heroes::Sprite * column : { left, background, right } )
                    engine4heroes::Blit( *column, 0, 0, display, menuX + column->x(), menuY + y, column->width(), h );
            }
            if ( visibleEnd >= end ) {
                if ( parchment != nullptr )
                    engine4heroes::Blit( *parchment, 0, 0, display, menuX + parchment->x(), menuY + end, parchment->width(), bottomSize->height() );
                engine4heroes::Blit( *bottom, display, menuX + bottom->x(), menuY + end + bottom->y() - bottomSize->y() );
                for ( size_t i = 0; i < rows.size(); ++i ) {
                    const engine4heroes::Rect r{ menuX + rows[i].x, menuY + rows[i].y, rows[i].width, rows[i].height };
                    // 🟡 The highlight bar's colour (FUN_0059EBC0( 200, 8 )) as the main menu's scroll menu draws it.
                    if ( static_cast<int32_t>( i ) == hovered )
                        engine4heroes::Fill( display, r.x, r.y, r.width, r.height, 0xFFA75A55u );
                    const engine4heroes::Text text{ items[i], { engine4heroes::FontSize::NORMAL,
                                                                static_cast<int32_t>( i ) == hovered ? engine4heroes::FontColor::WHITE : engine4heroes::FontColor::GRAY } };
                    text.draw( r.x, r.y + 6, r.width, display );
                }
            }
            else if ( !curls.empty() ) {
                const size_t frame = std::min( curls.size() - 1, static_cast<size_t>( ( visibleEnd - bodyTop ) * static_cast<int32_t>( curls.size() ) / std::max( 1, end - bodyTop ) ) );
                const engine4heroes::Sprite * curl = curls[frame];
                engine4heroes::Blit( *curl, display, menuX + curl->x(), menuY + visibleEnd + curl->y() - bottom->y() );
            }
            engine4heroes::Blit( *topBar, display, menuX + topBar->x(), menuY + topBar->y() );
            display.render();
        };
        if ( !previewPath.empty() ) {
            drawMenu( end, 0 );
            engine4heroes::save( display, previewPath );
            engine4heroes::Copy( under, display );
            return -1;
        }
        // FUN_008390D0's timer (20 ms): the body unrolls 40 px a tick.
        for ( int32_t visible = background->y(); visible < end; visible += 40 ) {
            events.HandleEvents( false, true );
            drawMenu( visible, -1 );
            std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) );
        }
        int32_t hovered = -2;
        while ( events.HandleEvents( true, true ) ) {
            const engine4heroes::Point mouse = events.getMouseCursorPos();
            int32_t now = -1;
            for ( size_t i = 0; i < rows.size(); ++i )
                if ( engine4heroes::Rect{ menuX + rows[i].x, menuY + rows[i].y, rows[i].width, rows[i].height } & mouse )
                    now = static_cast<int32_t>( i );
            if ( now != hovered ) {
                hovered = now;
                drawMenu( end, hovered );
            }
            if ( events.MouseClickLeft() ) {
                engine4heroes::Copy( under, display );
                display.render();
                return hovered;
            }
            if ( events.isMouseRightButtonPressed() || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                engine4heroes::Copy( under, display );
                display.render();
                return -1;
            }
        }
        return -1;
    }

    // C12a: the combat results dialog (t_combat_results_dialog, FUN_006AC080 / FUN_006AA620, COMBAT.md 22) on
    // layers.dialog.combat_results, centred: the title, the result's text, the winner (left) and the loser (right) each with
    // a portrait in its frame, "Victorious" / "Defeated", "Casualties" and the creatures lost; the cut scene's place stays
    // black (🟡 the Bink videos win_battle / lose_battle ... have no decoder yet). `winnerSide` -1: both sides died.
    struct ResultsDialog
    {
        engine4heroes::Rect ok{ 0, 0, 0, 0 };
    };

    // How the battle ended when it was not fought out (C12c): 1 the played side retreated, 2 it surrendered; the town its army goes to.
    // C17e: 5 the enemy retreated, 6 it surrendered and paid `amount` gold (FUN_006AC080's winner's view).
    struct ResultInfo
    {
        int32_t kind{ 0 };
        std::string town;
        int32_t amount{ 0 };
    };

    // C16e: the battle being shown is for a town (CombatSetup::town) - set as the battle starts.
    bool resultsAtTown = false;

    ResultsDialog drawCombatResults( engine4heroes::Image & output, const CombatArmies::Armies & armies, const int32_t winnerSide, const bool okHovered,
                                     const bool okPressed, const engine4heroes::Image * cutScene = nullptr, const ResultInfo * info = nullptr )
    {
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> layout = loadNamedLayers( "layers.dialog.combat_results.h4d" );
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> okArt = loadNamedLayers( "layers.button.ok.h4d" );
        const auto find = []( const std::vector<std::pair<std::string, engine4heroes::Sprite>> & pieces, const std::string & name ) -> const engine4heroes::Sprite * {
            for ( const auto & [pieceName, sprite] : pieces )
                if ( pieceName == name && !sprite.empty() )
                    return &sprite;
            return nullptr;
        };
        ResultsDialog result;
        const engine4heroes::Sprite * background = find( layout, "background" );
        if ( background == nullptr )
            return result;
        const int32_t left = ( output.width() - background->width() ) / 2;
        const int32_t top = ( output.height() - background->height() ) / 2;
        const auto place = [&]( const std::string & name ) -> engine4heroes::Rect {
            const engine4heroes::Sprite * marker = find( layout, name );
            return marker == nullptr ? engine4heroes::Rect{ 0, 0, 0, 0 } : engine4heroes::Rect{ left + marker->x(), top + marker->y(), marker->width(), marker->height() };
        };
        const auto write = [&]( const std::string & marker, const std::string & text, const engine4heroes::FontSize size, const engine4heroes::FontColor colour ) {
            const engine4heroes::Rect box = place( marker );
            if ( box.width <= 0 || text.empty() )
                return;
            const engine4heroes::Text line{ text, { size, colour } };
            const int32_t height = line.height( box.width );
            line.draw( box.x, box.y + std::max( 0, ( box.height - height ) / 2 ), box.width, output );
        };
        engine4heroes::Blit( *background, output, left, top );
        // The pieces that are art: the cut scene's frame, the portraits' frames.
        for ( const auto & [name, sprite] : layout )
            if ( name != "background" && !sprite.empty() && !isRegionMarker( sprite ) )
                engine4heroes::Blit( sprite, output, left + sprite.x(), top + sprite.y() );
        const engine4heroes::Rect scene = place( "cut_scene" );
        if ( scene.width > 0 )
            engine4heroes::Fill( output, scene.x, scene.y, scene.width, scene.height, 0xFF000000u );
        if ( scene.width > 0 && cutScene != nullptr && !cutScene->empty() )
            engine4heroes::Blit( *cutScene, output, scene.x + ( scene.width - cutScene->width() ) / 2, scene.y + ( scene.height - cutScene->height() ) / 2 );

        // The text: the played side's (side 0) view of how it ended (FUN_006AC080's cases 0 / 4 and 8). The fonts are the ones for the
        // boxes' heights (FUN_00875BC0, as every text window of this dialog), the result's text in font 20.
        const int32_t ended = info != nullptr ? info->kind : 0;
        std::string heroName;
        int32_t heroCount = 0;
        for ( const CombatArmies::Figure & figure : armies.figures )
            if ( figure.side == 0 && figure.stack.hero ) {
                heroName = figure.stack.heroName;
                ++heroCount;
            }
        const char * key = ended == 1 ? ( heroCount == 1 ? "one_hero_retreats.combat" : "player_retreats.combat" )
                           : ended == 2 ? "player_surrenders.combat"
                           : ended == 5 ? "enemy_retreats.combat"
                           : ended == 6 ? "enemy_surrenders.combat"
                           : winnerSide < 0 ? "both_died.combat"
                           : winnerSide == 0 ? "player_won_battle.combat"
                                             : "player_loses_battle.combat";
        const auto boxFont = [&]( const std::string & marker ) { return engine4heroes::fontForBoxHeight( std::max( 1, place( marker ).height ) ); };
        write( "title", Game::Town::stringsText( "combat_results_title.combat" ), boxFont( "title" ), engine4heroes::FontColor::GRAY );
        std::string resultText = Game::Town::stringsText( key );
        for ( const auto & [token, value] : { std::pair<const char *, std::string>{ "%Hero_names", heroName }, { "%Hero_name", heroName }, { "%town_name", info != nullptr ? info->town : std::string() },
                                                  { "%amount", info != nullptr ? std::to_string( info->amount ) : std::string() } } )
            for ( size_t at = resultText.find( token ); at != std::string::npos; at = resultText.find( token, at + value.size() ) )
                resultText.replace( at, std::strlen( token ), value );
        write( "combat_results_text", resultText, engine4heroes::fontForBoxHeight( 20 ), engine4heroes::FontColor::GRAY );

        // The winner on the left, the loser on the right (both sides when everyone died).
        const int32_t winner = winnerSide < 0 ? 0 : winnerSide;
        for ( int32_t column = 0; column < 2; ++column ) {
            const int32_t side = column == 0 ? winner : 1 - winner;
            const std::string prefix = column == 0 ? "winner" : "loser";
            // The portrait, whole (82 px) and centred in its frame: the army's hero, else its first creature (FUN_006AA620).
            const engine4heroes::Sprite * portrait = nullptr;
            for ( const CombatArmies::Figure & figure : armies.figures )
                if ( figure.side == side && figure.stack.hero && figure.stack.portrait82 != nullptr && !figure.stack.portrait82->empty() ) {
                    portrait = figure.stack.portrait82.get();
                    break;
                }
            if ( portrait == nullptr )
                for ( const CombatArmies::Figure & figure : armies.figures )
                    if ( figure.side == side && !figure.stack.hero && figure.startCount > 0 ) {
                        portrait = creaturePicture82( figure.stack.creature );
                        if ( portrait != nullptr )
                            break;
                    }
            if ( portrait != nullptr ) {
                // Centred on the frame's hole (the frame's own centre; the layout's 69 x 67 marker sits a few pixels off it).
                const engine4heroes::Rect frame = place( prefix + "_frame" );
                engine4heroes::Blit( *portrait, output, frame.x + ( frame.width - portrait->width() ) / 2, frame.y + ( frame.height - portrait->height() ) / 2 );
            }
            write( column == 0 ? "victor" : "defeated", Game::Town::stringsText( column == 0 ? "victorious.combat" : "defeated.combat" ),
                   boxFont( column == 0 ? "victor" : "defeated" ), engine4heroes::FontColor::GRAY );
            write( column == 0 ? "victor_losses" : "defeated_losses", Game::Town::stringsText( column == 0 ? "creatures_lost_victor.combat" : "creatures_lost_loser.combat" ),
                   boxFont( column == 0 ? "victor_losses" : "defeated_losses" ), engine4heroes::FontColor::GRAY );
            // The creatures lost, in the slot order: rings side by side, centred in the rings' area, each with its count in the inset.
            const engine4heroes::Rect rings = place( prefix + "_rings" );
            std::vector<std::pair<int32_t, int32_t>> lostStacks;
            // A fallen hero is the first ring: its portrait, no count (-1 marks it; the portraits are in `heroPictures`).
            std::vector<const engine4heroes::Sprite *> heroPictures;
            for ( const CombatArmies::Figure & figure : armies.figures )
                if ( figure.side == side && figure.stack.hero && figure.stack.count <= 0 && figure.stack.portrait52 != nullptr && !( ended == 1 && side == 0 ) ) {
                    lostStacks.emplace_back( -1, 0 );
                    heroPictures.push_back( figure.stack.portrait52.get() );
                }
            for ( const CombatArmies::Figure & figure : armies.figures )
                if ( figure.side == side && !figure.stack.hero && ( ended == 1 && side == 0 ? figure.startCount : figure.startCount - figure.stack.count ) > 0 )
                {
                    // One ring a kind of creature with the total lost, not one a stack (a retreat leaves the whole army behind, C12c).
                    const int32_t lost = ended == 1 && side == 0 ? figure.startCount : figure.startCount - figure.stack.count;
                    const auto same = std::find_if( lostStacks.begin(), lostStacks.end(), [&]( const std::pair<int32_t, int32_t> & entry ) { return entry.first == figure.stack.creature; } );
                    if ( same != lostStacks.end() )
                        same->second += lost;
                    else
                        lostStacks.emplace_back( figure.stack.creature, lost );
                }
            // The casualty rings: heroes4.exe's army-ring widget (FUN_0064FE00, layers.control.creature_select) at the side's `*_rings` marker. Its
            // `hero_<n>_of_<count>` markers place the rings - one row up to four, then two staggered rows - each a Ring_Released (82x80) with the
            // 52 px picture at hero_icon and the count on the inset; all of them relative to `hero_1_of_1`, where the art pieces sit.
            static const std::vector<std::pair<std::string, engine4heroes::Sprite>> ringWidget = loadNamedLayers( "layers.control.creature_select.h4d" );
            const engine4heroes::Sprite * single = find( ringWidget, "hero_1_of_1" );
            const engine4heroes::Sprite * ringArtPiece = find( ringWidget, "ring_released" );
            const engine4heroes::Sprite * icon = find( ringWidget, "hero_icon" );
            const engine4heroes::Sprite * inset = find( ringWidget, "inset" );
            const engine4heroes::Sprite * insetText = find( ringWidget, "inset_text" );
            const int32_t count = static_cast<int32_t>( std::min<size_t>( lostStacks.size(), 7 ) );
            if ( single != nullptr ) {
                for ( int32_t i = 0; i < count; ++i ) {
                    const engine4heroes::Sprite * slot = find( ringWidget, "hero_" + std::to_string( i + 1 ) + "_of_" + std::to_string( count ) );
                    if ( slot == nullptr )
                        continue;
                    // The offset from the lone ring's place to this one's, in the widget at the rings' marker.
                    const int32_t dx = rings.x + slot->x() - single->x(), dy = rings.y + slot->y() - single->y();
                    const bool heroRing = lostStacks[static_cast<size_t>( i )].first < 0;
                    const engine4heroes::Sprite * picture = heroRing ? ( static_cast<size_t>( i ) < heroPictures.size() ? heroPictures[static_cast<size_t>( i )] : nullptr )
                                                                     : creaturePicture( lostStacks[static_cast<size_t>( i )].first );
                    if ( picture != nullptr && !picture->empty() && icon != nullptr )
                        engine4heroes::Blit( *picture, output, dx + icon->x() + ( icon->width() - picture->width() ) / 2, dy + icon->y() + ( icon->height() - picture->height() ) / 2 );
                    if ( ringArtPiece != nullptr )
                        engine4heroes::Blit( *ringArtPiece, output, dx + ringArtPiece->x(), dy + ringArtPiece->y() );
                    if ( inset != nullptr && !heroRing ) {
                        engine4heroes::Blit( *inset, output, dx + inset->x(), dy + inset->y() );
                        if ( insetText != nullptr ) {
                            const engine4heroes::Text text{ std::to_string( lostStacks[static_cast<size_t>( i )].second ), { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                            text.draw( dx + insetText->x() + ( insetText->width() - text.width() ) / 2, dy + insetText->y() + ( insetText->height() - text.height() ) / 2 - 3, output );
                        }
                    }
                }
            }
        }
        // The button.
        result.ok = place( "ok_button" );
        const engine4heroes::Sprite * button = find( okArt, okPressed ? "pressed" : okHovered ? "highlighted" : "released" );
        if ( button == nullptr )
            button = find( okArt, "released" );
        if ( button != nullptr )
            engine4heroes::Blit( *button, output, result.ok.x, result.ok.y );
        return result;
    }

    // The cut scene of the results dialog (COMBAT.md 22): `<name>_intro` once, then `<name>_loop` for ever, as the dialog's
    // FUN_006A9B40 plays them; its pictures at the video's 15 fps (the time of each from its file), the sound queued as it is decoded.
    class CutScene
    {
    public:
        explicit CutScene( const std::string & name )
            : _name( name )
        {
            open( _name + "_intro" );
            if ( _player == nullptr )
                open( _name + "_loop" ), _looping = true;
            decode();
        }

        // The picture to show at `now` ms (the dialog's clock); `changed` says it is a new one.
        const engine4heroes::Image * frame( const uint32_t now, bool & changed )
        {
            changed = false;
            if ( _player == nullptr )
                return _shown.empty() ? nullptr : &_shown;
            if ( _started == 0 )
                _started = std::max<uint32_t>( now, 1 );
            while ( _pendingMs >= 0 && now - _started >= static_cast<uint32_t>( _pendingMs ) ) {
                std::swap( _shown, _pending );
                changed = true;
                decode();
                if ( _pendingMs < 0 ) {
                    // The end: the intro goes over to the loop, the loop starts again.
                    if ( !_looping ) {
                        _looping = true;
                        open( _name + "_loop" );
                    }
                    else if ( _player != nullptr ) {
                        _player->rewind();
                    }
                    _started = now;
                    decode();
                    if ( _pendingMs < 0 )
                        break;
                }
            }
            return _shown.empty() ? nullptr : &_shown;
        }

    private:
        void open( const std::string & video )
        {
            _player = Video::Player::open( video );
        }

        void decode()
        {
            _pendingMs = _player != nullptr ? _player->next( _pending ) : -1;
            if ( _player != nullptr )
                _speaker.queue( _player->takeAudio(), _player->audioRate() );
        }

        std::string _name;
        std::unique_ptr<Video::Player> _player;
        Video::Speaker _speaker;
        engine4heroes::Image _shown;
        engine4heroes::Image _pending;
        int32_t _pendingMs{ -1 };
        uint32_t _started{ 0 };
        bool _looping{ false };
    };

    // Runs the dialog until OK (a click, Enter or Escape); the combat.win / combat.lose music plays with it, and the cut scene of
    // the result (win_battle for the winner, lose_battle for the loser) in its place.
    void showCombatResults( const CombatArmies::Armies & armies, const int32_t winnerSide, const ResultInfo * info = nullptr )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        engine4heroes::Image under( display.width(), display.height() );
        engine4heroes::Copy( display, under );
        // C16e (COMBAT.md 30k), FUN_006AC080: in a battle for a town (battlefield +0x36D, the battle's +0xC4 town) every result plays
        // capture_town when the attacker won and defend_town otherwise (the defender held, or everyone died) - the text stays the result's.
        CutScene cutScene( resultsAtTown ? ( winnerSide == 0 ? "capture_town" : "defend_town" )
                           : info != nullptr && info->kind == 1 ? "retreat"
                           : info != nullptr && info->kind == 2 ? "surrender"
                           : winnerSide == 0                    ? "win_battle"
                                                                : "lose_battle" );
        const auto clock = []() { return static_cast<uint32_t>( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now().time_since_epoch() ).count() ); };
        bool changed = false;
        const engine4heroes::Image * picture = cutScene.frame( clock(), changed );
        const ResultsDialog frame = drawCombatResults( display, armies, winnerSide, false, false, picture, info );
        display.render();
        if ( std::getenv( "H4_COMBAT_SHOT" ) != nullptr ) {
            engine4heroes::save( display, std::string( std::getenv( "H4_COMBAT_SHOT" ) ) + ".results.bmp" );
            return;
        }
        AudioManager::PlayMusicAsync( winnerSide == 0 ? AudioId::COMBAT_WIN : AudioId::COMBAT_LOSE, Music::PlaybackMode::PLAY_ONCE );
        bool lastHover = false;
        bool lastPressed = false;
        while ( events.HandleEvents( true, true ) ) {
            const bool hover = events.isMouseCursorPosInArea( frame.ok );
            const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( frame.ok );
            picture = cutScene.frame( clock(), changed );
            if ( changed || hover != lastHover || pressed != lastPressed ) {
                lastHover = hover;
                lastPressed = pressed;
                engine4heroes::Copy( under, display );
                drawCombatResults( display, armies, winnerSide, hover, pressed, picture, info );
                display.render();
            }
            if ( events.MouseClickLeft( frame.ok ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                break;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) )
                break;
            std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
        }
        engine4heroes::Copy( under, display );
        display.render();
    }

    // C8d: a floating number (FUN_005661F0, COMBAT.md 16f): "-%i" in the stack's player colour (FUN_005F7420) with a black
    // second colour, in the font for (battlefield width x 40 / 1180) px, the combat_messages icon after it.
    struct FloatingNumber
    {
        std::string text;
        uint32_t colour{ 0xFFFFFFFFu };
        std::string icon; // layers.icons.combat_messages: damage, death, ...
        int32_t x{ 0 }; // the screen point it starts at
        int32_t y{ 0 };
        uint32_t start{ 0 };
        uint32_t life{ 3000 }; // FUN_005661F0: 300000 / the combat speed % ms
    };

    // The player colours of the numbers (FUN_005F7420's table, stored blue-green-red): red, blue, green, orange, purple,
    // teal, gray.
    uint32_t playerNumberColour( const int32_t player )
    {
        static constexpr std::array<uint32_t, 7> colours{ 0xFFFF0000u, 0xFF203EFFu, 0xFF64FF30u, 0xFFFFA021u, 0xFFFF27FFu, 0xFF03D9FFu, 0xFFD9D9D9u };
        return colours[static_cast<size_t>( std::clamp( player, 0, 6 ) )];
    }

    // COMBAT.md 18l, FUN_00575960 / FUN_005F7150: the spell animations ("animation.spell.<name>.h4d": images on a common canvas, then
    // the trailer's frame order and milliseconds per frame, File::getAnimation) played over a stack - once when an effect goes on
    // (FUN_00575960(stack, spell), at the combat speed), and looped while Hypnotize / Charm (hypnotize_effect) or Berserk
    // (berserk_effect) holds (FUN_005F7150, speed 100). Its bottom centre sits on the stack's head (FUN_005F6FE0).
    struct SpellArt
    {
        File::Animation animation;
        int32_t left{ 0 }, top{ 0 }, right{ 0 }, bottom{ 0 }; // the union of the images on the canvas
    };

    // The art for a resource name stem ("stun"), tried as given, lower case and with underscores for spaces; null when there is none.
    const SpellArt * spellArt( const std::string & stem )
    {
        static std::map<std::string, std::unique_ptr<SpellArt>> cache;
        const auto found = cache.find( stem );
        if ( found != cache.end() )
            return found->second.get();
        std::string lower = stem, underscored = stem, lowerUnderscored;
        std::transform( lower.begin(), lower.end(), lower.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
        std::replace( underscored.begin(), underscored.end(), ' ', '_' );
        lowerUnderscored = lower;
        std::replace( lowerUnderscored.begin(), lowerUnderscored.end(), ' ', '_' );
        std::unique_ptr<SpellArt> art;
        for ( const std::string & name : { stem, lower, underscored, lowerUnderscored } ) {
            const std::string resource = "animation.spell." + name + ".h4d";
            const std::vector<uint8_t> data = Assets::getRawResource( resource );
            SpellArt candidate;
            if ( data.empty() || !File::getAnimation( resource, data, candidate.animation ) || candidate.animation.frames.empty() )
                continue;
            bool first = true;
            for ( const engine4heroes::Sprite & image : candidate.animation.images ) {
                if ( image.empty() )
                    continue;
                candidate.left = first ? image.x() : std::min( candidate.left, image.x() );
                candidate.top = first ? image.y() : std::min( candidate.top, image.y() );
                candidate.right = first ? image.x() + image.width() : std::max( candidate.right, image.x() + image.width() );
                candidate.bottom = first ? image.y() + image.height() : std::max( candidate.bottom, image.y() + image.height() );
                first = false;
            }
            if ( first )
                continue;
            candidate.animation.frameMs = std::max( 20, candidate.animation.frameMs );
            art = std::make_unique<SpellArt>( std::move( candidate ) );
            break;
        }
        return cache.emplace( stem, std::move( art ) ).first->second.get();
    }

    // COMBAT.md 17a, FUN_00575F70 -> FUN_00865580 (the table at 0x00AC72E0): the effect a battle cast puts - Luck 0x46 -> Fortune,
    // Morale 0x67 -> Mirth, Immortality 0x74 -> Guardian Angel, every other spell itself. All the put's callers (single and mass) map it.
    int32_t putEffectOf( const int32_t spell )
    {
        switch ( spell ) {
        case 0x46:
            return CombatEffects::FORTUNE;
        case CombatEffects::MORALE:
            return CombatEffects::MIRTH;
        case 0x74:
            return CombatEffects::GUARDIAN_ANGEL;
        default:
            return spell;
        }
    }

    // S7 (COMBAT.md 28j), FUN_00656C20 -> FUN_00656EF0: the creatures that cast and what - 31 (creature, spell) pairs set into a 24-byte mask per
    // creature (the first with flag 0x2000000 also kept as its own): archangel Resurrection; archdevil Summon Demon (160); faerie dragon Lightning, Confusion,
    // Fire Ring, Fireball; genie Ice Bolt, Slow, Cowardice, Create Illusion, Song of Peace, Mirth; leprechaun Fortune; mage Magic Fist, Curse, Poison,
    // Raise Skeletons, Blur; nightmare Terror; ogre mage Bloodlust; phoenix Rebirth; satyr Mirth; water elemental Ice Bolt, Quicksand, Fatigue,
    // Weakness; evil sorceress Implosion, Mass Cancellation, Banish, Mass Slow; dark champion Terror. 🟡 The archangel's pair is read from the
    // decompiler's missing first slot.
    const std::vector<int32_t> & creatureSpellIds( const int32_t creature )
    {
        static const std::map<int32_t, std::vector<int32_t>> table{ { 1, { 0x85 } },
                                                                    { 15, { 0xA0 } },
                                                                    { 21, { 0x45, 0x15, 0x29, 0x2B } },
                                                                    { 24, { 0x3F, 0x69, 0x16, 0x40, 0x90, 0x94 } },
                                                                    { 34, { 0x30 } },
                                                                    { 35, { 0x48, 0x17, 0x6F, 0x7D, 0x6D } },
                                                                    { 43, { 0xB4 } },
                                                                    { 45, { 0x0D } },
                                                                    { 48, { 0x81 } },
                                                                    { 51, { 0x94 } },
                                                                    { 62, { 0x3F, 0x7B, 0x8D, 0xB9 } },
                                                                    { 68, { 0x41, 0x51, 0x05, 0x60 } },
                                                                    { 70, { 0xB4 } } };
        static const std::vector<int32_t> none;
        const auto found = table.find( creature );
        return found == table.end() ? none : found->second;
    }

    // FUN_0063DD90: a creature stack's power for a spell - Rebirth: the spell's at the count x 100 %; a damage or summoning spell (flags 0x4002000) and
    // Resurrection: the table's Spell Power x the count %; any other the spell's base (FUN_00865200 at level 0). 🟡 The grail bonus (FUN_00410040) left out.
    int32_t creatureSpellPower( const CombatArmies::Figure & figure, const int32_t spell )
    {
        const Game::Town::CreatureInfo * creature = Game::Town::creatureInfoById( figure.stack.creature );
        const Game::Spells::Info & info = Game::Spells::info( spell );
        const int32_t count = std::max( figure.stack.count, 1 );
        if ( spell == 0x81 )
            return Game::Spells::power( spell, 0, count * 100 );
        if ( info.damage || info.summoning || spell == 0x85 )
            return Game::Spells::power( spell, 0, ( creature != nullptr ? creature->spellPower : 0 ) * 100 * count / 100 );
        return Game::Spells::power( spell, 0, 100 );
    }

    // S7: whether a creature stack can cast now (spell points left, spells it may choose - the phoenix's Rebirth goes by itself, C10d).
    bool creatureCaster( const CombatArmies::Figure & figure )
    {
        if ( figure.stack.hero || figure.spellPoints <= 0 || figure.stack.count <= 0 )
            return false;
        const std::vector<int32_t> & spells = creatureSpellIds( figure.stack.creature );
        return std::any_of( spells.begin(), spells.end(), []( const int32_t spell ) { return spell != 0x81; } );
    }

    // S7: a creature stack's spells with their powers for its count now (the cast functions read the stack's spell list, as a hero's).
    void refreshCreatureSpells( CombatArmies::Figure & figure )
    {
        if ( figure.stack.hero )
            return;
        figure.stack.spells.clear();
        for ( const int32_t spell : creatureSpellIds( figure.stack.creature ) )
            if ( spell != 0x81 )
                figure.stack.spells.emplace_back( spell, creatureSpellPower( figure, spell ) );
    }

    int32_t creatureMaxSpellPoints( const CombatArmies::Figure & figure )
    {
        const Game::Town::CreatureInfo * creature = Game::Town::creatureInfoById( figure.stack.creature );
        return creature != nullptr ? creature->spellPoints : 0;
    }

    // The animation of a spell effect: the table's name, but for the effects heroes4.exe names otherwise.
    const SpellArt * spellArtOf( const int32_t spell )
    {
        switch ( spell ) {
        case CombatEffects::FROZEN:
            return spellArt( "freeze" );
        case CombatEffects::BIND:
            return spellArt( "binding" );
        case CombatEffects::HYPNOTIZE:
        case CombatEffects::CHARM:
            return spellArt( "hypnotize" );
        case CombatEffects::STONE_GAZE:
            return spellArt( "Stone_Gaze" );
        case CombatEffects::DEVOUR:
            return spellArt( "Devour" );
        default:
            return spellArt( Game::Spells::info( spell ).name );
        }
    }

    // The number's text in that colour: the white font drawn on a clear image and tinted.
    engine4heroes::Image colouredText( const std::string & text, const engine4heroes::FontSize size, const uint32_t colour )
    {
        const engine4heroes::Text line{ text, { size, engine4heroes::FontColor::WHITE } };
        engine4heroes::Image image( std::max( 1, line.width() + 2 ), std::max( 1, line.height() + 2 ) );
        image.reset();
        line.draw( 0, 0, image );
        uint32_t * pixels = image.image();
        const uint32_t r = ( colour >> 16 ) & 0xFFu, g = ( colour >> 8 ) & 0xFFu, b = colour & 0xFFu;
        for ( int32_t i = 0; i < image.width() * image.height(); ++i ) {
            const uint32_t p = pixels[i];
            if ( ( p >> 24 ) == 0 )
                continue;
            // The image keeps red in the low byte (0xAABBGGRR).
            pixels[i] = ( p & 0xFF000000u ) | ( ( ( p >> 16 ) & 0xFFu ) * b / 255 ) << 16 | ( ( ( p >> 8 ) & 0xFFu ) * g / 255 ) << 8 | ( ( p & 0xFFu ) * r / 255 );
        }
        return image;
    }

    // C8c: the stack dialog (t_dialog_combat_creature, FUN_006A2940, COMBAT.md 16) on layers.dialog.combat.creature, drawn
    // centred over the screen: the creature's 82 px picture in the ring, "<count> <Name>" and its alignment, the statistics
    // (FUN_006A5060) each on a Value_Background under its icon, morale and luck, up to five ability icons, and the spell
    // effect columns' headers. `area` gets each piece's place on the screen, for the help.
    // A spell's 52 px icon (icons.spells.<school>.52, by the spell's name) scaled to `size` px square, each pixel the average of the source pixels it
    // covers (the colour weighted by its alpha). Empty when the spell has no icon.
    engine4heroes::Sprite spellIconScaled( const int32_t spell, const int32_t size )
    {
        const Game::Spells::Info & info = Game::Spells::info( spell );
        // The pieces are named by the spell's keyword ("Holy Armor", "Ray of Suffering", "Mass_Blur"); its own school's set first, then the others
        // (Fire Resistance is in Life's).
        static const std::array<std::vector<std::pair<std::string, engine4heroes::Sprite>>, 5> sets{
            loadNamedLayers( Game::Spells::iconResource( 0, 52 ) ), loadNamedLayers( Game::Spells::iconResource( 1, 52 ) ), loadNamedLayers( Game::Spells::iconResource( 2, 52 ) ),
            loadNamedLayers( Game::Spells::iconResource( 3, 52 ) ), loadNamedLayers( Game::Spells::iconResource( 4, 52 ) ) };
        const auto key = []( std::string text ) {
            text = lowerCase( text );
            std::replace( text.begin(), text.end(), '_', ' ' );
            return text;
        };
        const engine4heroes::Sprite * source = nullptr;
        for ( const std::string & wanted : { key( info.keyword ), key( info.name ) } )
            for ( int32_t step = 0; step < 5 && source == nullptr && !wanted.empty(); ++step ) {
                const int32_t school = info.school >= 0 && info.school < 5 ? ( info.school + step ) % 5 : step;
                for ( const auto & [name, sprite] : sets[static_cast<size_t>( school )] )
                    if ( !sprite.empty() && key( name ) == wanted )
                        source = &sprite;
            }
        if ( source == nullptr || size <= 0 )
            return {};
        const int32_t w = source->width(), h = source->height();
        const int32_t outW = std::max( 1, w * size / std::max( h, 1 ) ), outH = size;
        engine4heroes::Sprite result( outW, outH );
        result.reset();
        const uint32_t * in = source->image();
        uint32_t * out = result.image();
        for ( int32_t y = 0; y < outH; ++y )
            for ( int32_t x = 0; x < outW; ++x ) {
                const int32_t x0 = x * w / outW, x1 = std::max( x0 + 1, ( x + 1 ) * w / outW );
                const int32_t y0 = y * h / outH, y1 = std::max( y0 + 1, ( y + 1 ) * h / outH );
                uint64_t a = 0, r = 0, g = 0, b = 0, n = 0;
                for ( int32_t sy = y0; sy < y1; ++sy )
                    for ( int32_t sx = x0; sx < x1; ++sx ) {
                        const uint32_t p = in[sy * w + sx];
                        const uint32_t alpha = p >> 24;
                        a += alpha;
                        r += ( p >> 16 & 0xFF ) * alpha;
                        g += ( p >> 8 & 0xFF ) * alpha;
                        b += ( p & 0xFF ) * alpha;
                        ++n;
                    }
                if ( a == 0 )
                    continue;
                out[y * outW + x] = static_cast<uint32_t>( ( a / n ) << 24 | ( r / a ) << 16 | ( g / a ) << 8 | ( b / a ) );
            }
        return result;
    }

    // COMBAT.md 16d (FUN_006A68B0): the spells on a stack as its dialog lists them - [0] the curses (the Curse column), [1] the blessings (the
    // Blessing column), each in spell id order.
    std::array<std::vector<int32_t>, 2> stackSpellLists( const CombatArmies::Figure & figure )
    {
        std::array<std::vector<int32_t>, 2> lists;
        for ( const CombatArmies::Figure::SpellEffect & effect : figure.effects ) {
            const Game::Spells::Info & spell = Game::Spells::info( effect.spell );
            if ( spell.curse )
                lists[0].push_back( effect.spell );
            if ( spell.blessing )
                lists[1].push_back( effect.spell );
        }
        for ( std::vector<int32_t> & list : lists ) {
            std::sort( list.begin(), list.end() );
            list.erase( std::unique( list.begin(), list.end() ), list.end() );
        }
        return lists;
    }

    // The scroll bars' pages: four spells to a page, (count - 1) / 4 the last (FUN_0083AC10's maximum).
    int32_t lastSpellPage( const std::vector<int32_t> & list )
    {
        return list.empty() ? 0 : static_cast<int32_t>( ( list.size() - 1 ) / 4 );
    }

    // A layers.control.vertical_scroll bar in `box` (t_scrollbar, FUN_0083AC10): Up (50 px) and Down (56 px) - pressed while `held` is -1 / 1 -
    // the tiled track between and the thumb at `value` of 0 .. `maximum`.
    void drawVerticalScroll( engine4heroes::Image & output, const engine4heroes::Rect & box, const int32_t value, const int32_t maximum, const int32_t held )
    {
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> art = loadNamedLayers( "layers.control.vertical_scroll.h4d" );
        const auto piece = [&]( const std::string & name ) -> const engine4heroes::Sprite * {
            for ( const auto & [pieceName, sprite] : art )
                if ( lowerCase( pieceName ) == name && !sprite.empty() )
                    return &sprite;
            return nullptr;
        };
        const engine4heroes::Sprite * up = piece( held < 0 ? "up_pressed" : "up_released" );
        const engine4heroes::Sprite * down = piece( held > 0 ? "down_pressed" : "down_released" );
        const engine4heroes::Sprite * track = piece( "background" );
        const engine4heroes::Sprite * thumb = piece( "thumb" );
        if ( up == nullptr || down == nullptr || track == nullptr || thumb == nullptr || box.height <= up->height() + down->height() )
            return;
        const int32_t x = box.x + ( box.width - up->width() ) / 2;
        const int32_t trackTop = box.y + up->height();
        const int32_t trackBottom = box.y + box.height - down->height();
        for ( int32_t y = trackTop; y < trackBottom; y += track->height() )
            engine4heroes::Blit( *track, 0, 0, output, x, y, track->width(), std::min( track->height(), trackBottom - y ) );
        engine4heroes::Blit( *up, output, x, box.y );
        engine4heroes::Blit( *down, output, x, trackBottom );
        const int32_t travel = std::max( 0, trackBottom - trackTop - thumb->height() );
        const int32_t thumbY = trackTop + ( maximum > 0 ? std::clamp( value, 0, maximum ) * travel / maximum : 0 );
        engine4heroes::Blit( *thumb, output, x + thumb->x(), thumbY );
    }

    // `pages`: the curse and blessing scroll bars' pages; `okLook` 0 released, 1 highlighted, 2 pressed; `scrollHeld`: the arrows held on the two
    // bars (-1 up, 1 down).
    void drawCreatureDialog( engine4heroes::Image & output, const CombatArmies::Figure & figure,
                             std::vector<std::pair<std::string, engine4heroes::Rect>> & area, const std::array<int32_t, 2> & pages = { 0, 0 },
                             const int32_t okLook = 0, const std::array<int32_t, 2> & scrollHeld = { 0, 0 } )
    {
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> layout = loadNamedLayers( "layers.dialog.combat.creature.h4d" );
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> pictures82 = loadNamedLayers( "layers.icons.creatures.82.h4d" );
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> moraleIcons = loadNamedLayers( "layers.icons.morale.44.h4d" );
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> abilityIcons = loadNamedLayers( "layers.icons.skills.creature.52.h4d" );
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> okArt = loadNamedLayers( "layers.button.ok.h4d" );
        const auto find = []( const std::vector<std::pair<std::string, engine4heroes::Sprite>> & pieces, const std::string & name ) -> const engine4heroes::Sprite * {
            for ( const auto & [pieceName, sprite] : pieces )
                if ( pieceName == name && !sprite.empty() )
                    return &sprite;
            return nullptr;
        };
        const engine4heroes::Sprite * background = find( layout, "background" );
        if ( background == nullptr )
            return;
        const int32_t left = ( output.width() - background->width() ) / 2;
        const int32_t top = ( output.height() - background->height() ) / 2;
        area.clear();
        const auto place = [&]( const std::string & name ) -> engine4heroes::Rect {
            const engine4heroes::Sprite * marker = find( layout, name );
            return marker == nullptr ? engine4heroes::Rect{ 0, 0, 0, 0 } : engine4heroes::Rect{ left + marker->x(), top + marker->y(), marker->width(), marker->height() };
        };
        const auto centred = [&]( const engine4heroes::Sprite & sprite, const engine4heroes::Rect & box ) {
            engine4heroes::Blit( sprite, output, box.x + ( box.width - sprite.width() ) / 2, box.y + ( box.height - sprite.height() ) / 2 );
        };
        // FUN_006A7020(marker, text, font height (0: the marker's), centred): black.
        const auto write = [&]( const std::string & marker, const std::string & text, const int32_t fontHeight = 0 ) {
            const engine4heroes::Rect box = place( marker );
            if ( box.width <= 0 || text.empty() )
                return;
            const engine4heroes::Text line{ text, { engine4heroes::fontForBoxHeight( fontHeight > 0 ? fontHeight : box.height ), engine4heroes::FontColor::GRAY } };
            line.draw( box.x + ( box.width - line.width() ) / 2, box.y + ( box.height - line.height() ) / 2, output );
        };

        engine4heroes::Blit( *background, output, left + background->x(), top + background->y() );
        // The picture (the creature's vtable +0x48 at 0x52 px: the 82 px set) at the portrait marker, the ring over it.
        if ( figure.stack.hero ) {
            // C11c: the hero's 82 px portrait at the marker.
            if ( figure.stack.portrait82 != nullptr && !figure.stack.portrait82->empty() ) {
                const engine4heroes::Rect r = place( "portrait" );
                engine4heroes::Blit( *figure.stack.portrait82, output, r.x, r.y );
            }
        }
        else {
            std::string keyword = lowerCase( AdvActor::creatureKeyword( figure.stack.creature ) );
            const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( figure.stack.creature );
            const engine4heroes::Sprite * picture = find( pictures82, keyword );
            if ( picture == nullptr && info != nullptr )
                picture = find( pictures82, lowerCase( info->name ) );
            if ( picture != nullptr ) {
                const engine4heroes::Rect r = place( "portrait" );
                engine4heroes::Blit( *picture, output, r.x, r.y );
            }
        }
        // The art: every piece but the markers, the frame's own variants and the two morale pictures it never shows.
        static const std::array<const char *, 6> skipped{ "background", "portrait_ring", "value_background", "bad_morale", "good_morale", "ok_button" };
        for ( const auto & [name, sprite] : layout ) {
            if ( sprite.empty() || isRegionMarker( sprite ) || std::find( skipped.begin(), skipped.end(), name ) != skipped.end() )
                continue;
            engine4heroes::Blit( sprite, output, left + sprite.x(), top + sprite.y() );
            area.emplace_back( name, engine4heroes::Rect{ left + sprite.x(), top + sprite.y(), sprite.width(), sprite.height() } );
        }
        if ( const engine4heroes::Sprite * ring = find( layout, "portrait_ring" ) )
            engine4heroes::Blit( *ring, output, left + ring->x(), top + ring->y() );
        if ( const engine4heroes::Sprite * ok = find( okArt, okLook == 2 ? "pressed" : okLook == 1 ? "highlighted" : "released" ) ) {
            const engine4heroes::Rect r = place( "ok_button" );
            engine4heroes::Blit( *ok, output, r.x, r.y );
            area.emplace_back( "ok_button", r );
        }

        const bool isHero = figure.stack.hero;
        const Game::Town::CreatureInfo * info = isHero ? nullptr : Game::Town::creatureInfoById( figure.stack.creature );
        CombatMelee::Numbers numbers;
        if ( ( !isHero && info == nullptr ) || !CombatMelee::numbers( figure, numbers ) )
            return;
        if ( isHero ) {
            // C11c (FUN_006A2940): a hero's name, level and class.
            write( "name", figure.stack.heroName );
            write( "level", "Level " + std::to_string( std::max( figure.stack.level, 1 ) ) );
            write( "class", figure.stack.heroClass );
        }
        else {
            // "%i " + the name, capitalised (FUN_0074F600); the alignment (FUN_008A8E70).
            std::string name = std::to_string( figure.stack.count ) + " " + ( figure.stack.count == 1 ? info->name : info->plural );
            if ( figure.stack.count > 0 )
                name[std::to_string( figure.stack.count ).size() + 1] = static_cast<char>( std::toupper( static_cast<unsigned char>( name[std::to_string( figure.stack.count ).size() + 1] ) ) );
            write( "name", name );
            write( "alignment", Game::creatureAlignmentName( figure.stack.creature ) );
        }

        // Each value on a Value_Background (8 px up and left of the value's box, as the layout's own one under Shots_Value).
        const std::string notApplicable = Game::Town::stringsText( "not_applicable.dialog" );
        const bool shooter = figure.stack.ranged;
        const double z = figure.defending ? 1.25 : 1.0;
        // C11c: a hero's attack and defense are shown 10 x (its skills' help: "increases the hero's Melee Attack to 15"; the army screen does the same).
        const double scale = isHero ? 10.0 : 1.0;
        const double rangedBase = isHero ? numbers.rangedAttack : numbers.attack;
        const double defenseBase = numbers.defense * ( isHero ? numbers.defenseMultiplier : 1.0 );
        const std::vector<std::tuple<std::string, std::string, int32_t>> values{
            { "hit_points_value", std::to_string( numbers.hitPoints ), 0 },
            { "wounds_value", std::to_string( std::max( 0, numbers.hitPoints - figure.wounds ) ), 0 },
            { "melee_attack_value", std::to_string( static_cast<int32_t>( ( shooter && !isHero ? numbers.attack * 0.5 : numbers.attack ) * scale * CombatEffects::attackFactor( figure, false ) ) ), 0 },
            { "damage_value", std::to_string( std::max( 1, numbers.damageLow ) ) + "-" + std::to_string( std::max( 1, numbers.damageHigh ) ), 16 },
            { "ranged_attack_value", shooter ? std::to_string( static_cast<int32_t>( rangedBase * scale * CombatEffects::attackFactor( figure, true ) ) ) : notApplicable, shooter ? 0 : 16 },
            { "shots_value", !shooter ? notApplicable : CombatMelee::hasAbility( figure, "unlimited_shots" ) ? Game::Town::stringsText( "infinity_abbreviation.misc" )
                                                                                                    : std::to_string( figure.shots ),
              shooter ? 0 : 16 },
            { "melee_defense_value", std::to_string( static_cast<int32_t>( defenseBase * scale * z * CombatEffects::defenseFactor( figure, false ) ) ), 0 },
            { "ranged_defense_value", std::to_string( static_cast<int32_t>( defenseBase * scale * z * CombatEffects::defenseFactor( figure, true ) ) ), 0 },
            { "movement_value", std::to_string( CombatEffects::movement( figure ) / 300 ), 0 }, // C10e: with the effects
            // FUN_006A5060: "%i" or, when the speed differs from the stack's own (vtable +0x54 of its type), "%i (%+i)".
            { "speed_value",
              CombatEffects::speed( figure ) == figure.stack.speed
                  ? std::to_string( CombatEffects::speed( figure ) )
                  : std::to_string( CombatEffects::speed( figure ) ) + " (" + ( CombatEffects::speed( figure ) > figure.stack.speed ? "+" : "" )
                        + std::to_string( CombatEffects::speed( figure ) - figure.stack.speed ) + ")",
              0 },
            { "spell_points_value", std::to_string( isHero ? figure.stack.spellPoints : figure.spellPoints ), 0 } };
        // FUN_006A3490: under each of the thirteen icons - morale and luck too - a copy of Value_Background, placed as the layout's own one is
        // to the Shots icon (FUN_00597E50(value_background, icon - shots)).
        if ( const engine4heroes::Sprite * valueBackground = find( layout, "value_background" ) )
            if ( const engine4heroes::Sprite * shotsIcon = find( layout, "shots" ) )
                for ( const char * icon : { "damage", "melee_attack", "melee_defense", "hit_points", "hits_left", "morale", "luck", "ranged_attack", "ranged_defense",
                                            "shots", "spell_points", "movement", "speed" } )
                    if ( const engine4heroes::Sprite * at = find( layout, icon ) )
                        engine4heroes::Blit( *valueBackground, output, left + valueBackground->x() + at->x() - shotsIcon->x(),
                                             top + valueBackground->y() + at->y() - shotsIcon->y() );
        for ( const auto & [marker, text, fontHeight] : values )
            write( marker, text, fontHeight );
        // Morale and luck (C9, FUN_005F0020 / vtable +0x34): the 44 px icon of the value ("<n> morale") and "0" / "%+i".
        for ( const auto & [marker, word, value] : { std::tuple<const char *, const char *, int32_t>{ "morale", "morale", CombatTurns::morale( figure ) },
                                                     { "luck", "luck", CombatTurns::luck( figure ) } } ) {
            if ( const engine4heroes::Sprite * icon = find( moraleIcons, std::to_string( value ) + " " + word ) )
                centred( *icon, place( marker ) );
            write( std::string( marker ) + "_text", value == 0 ? std::string( "0" ) : ( value > 0 ? "+" : "" ) + std::to_string( value ) );
        }
        // C15 / S4 (COMBAT.md 16d, FUN_006A68B0): the spells on the stack - each effect whose spell has the Curse column (flag 0x1000) in curse_spell_1..4,
        // each with the Blessing column (0x200) in blessing_spell_1..4, in spell id order; the window (FUN_00863A50) shows the spell's icon at the slot's
        // height (FUN_00863040: the 52 px set scaled to 45). More than four: the list's scroll bar (curse_scrollbar / blessing_scrollbar, FUN_0083AC10
        // 0 .. (count - 1) / 4) pages it four at a time (LAB_006A6770 / LAB_006A6810: spells page x 4 ..). 🟡 Not yet: the spell's name as the help,
        // the extra blessing 0xBF (stack +0xA6C > 0).
        {
            const std::array<std::vector<int32_t>, 2> lists = stackSpellLists( figure );
            for ( size_t which = 0; which < 2; ++which ) {
                const std::vector<int32_t> & list = lists[which];
                const int32_t page = std::clamp( pages[which], 0, lastSpellPage( list ) );
                if ( list.size() > 4 ) {
                    const std::string bar = which == 0 ? "curse_scrollbar" : "blessing_scrollbar";
                    const engine4heroes::Rect r = place( bar );
                    drawVerticalScroll( output, r, page, lastSpellPage( list ), scrollHeld[which] );
                    area.emplace_back( bar, r );
                }
                const char * prefix = which == 0 ? "curse_spell_" : "blessing_spell_";
                for ( size_t i = 0; i < 4 && static_cast<size_t>( page ) * 4 + i < list.size(); ++i ) {
                    const int32_t spell = list[static_cast<size_t>( page ) * 4 + i];
                    const engine4heroes::Rect r = place( prefix + std::to_string( i + 1 ) );
                    const engine4heroes::Sprite icon = spellIconScaled( spell, r.height );
                    if ( r.width <= 0 || icon.empty() )
                        continue;
                    engine4heroes::Blit( icon, output, r.x + ( r.width - icon.width() ) / 2, r.y + ( r.height - icon.height() ) / 2 );
                    area.emplace_back( "spell:" + Game::Spells::info( spell ).name, r );
                }
            }
        }
        // The abilities (the creature's traits +0xC0 list, FUN_00851C90): up to five icons in skill_1..5.
        int32_t slot = 1;
        if ( isHero ) {
            // C11c (FUN_00851F20): the hero's first five skills.
            for ( const auto & icon : figure.stack.skillIcons ) {
                if ( slot > 5 )
                    break;
                if ( icon != nullptr && !icon->empty() )
                    centred( *icon, place( "skill_" + std::to_string( slot ) ) );
                ++slot;
            }
            return;
        }
        for ( const std::string ability : Game::creatureAbilityKeywords( figure.stack.creature ) ) {
            if ( slot > 5 )
                break;
            if ( const engine4heroes::Sprite * icon = find( abilityIcons, lowerCase( ability ) ) ) {
                const engine4heroes::Rect r = place( "skill_" + std::to_string( slot ) );
                centred( *icon, r );
                area.emplace_back( "ability:" + ability, r );
                ++slot;
            }
        }
    }

    // The combat screen's arrow (layers.cursor.combat.normal, its hot spot at the tip).
    void showCombatPointer()
    {
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> pointer = loadNamedLayers( "layers.cursor.combat.normal.h4d" );
        if ( pointer.empty() || pointer.front().second.empty() ) {
            Cursor::Get().SetThemes( Cursor::POINTER, true );
            return;
        }
        Cursor::Get().setCustomImage( pointer.front().second, { 0, 0 } );
    }

    // The battlefield: its ground (C2), obstacles (C3) and armies (C4), drawn at 1180x1024 as the game
    // builds it and shrunk for the 800 and 1024 screens (692x600, 885x768) the way FUN_00587620 does.
    struct BattleScene
    {
        Battlefield::Field field;
        TerrainRaster::Surface ground; // the ground alone, full size
        std::vector<CombatObstacles::Sprite> obstacles;
        std::vector<CombatObstacles::Obstacle> obstacleList; // what stands in the way (C5's path search)
        CombatArmies::Armies armies;
        engine4heroes::Rect area{ 0, 0, 0, 0 };
        int32_t family{ 1 }; // the battle tile's terrain family, for the grid's colours
        // What the turn adds (C5): the acting stack's reach (shaded) and the grid.
        CombatTurns::Reach reach;
        bool showGrid{ false };
        bool showShading{ true };
        // C6: the blows' random numbers (FUN_00603690 drawn at the stacks' ids).
        uint32_t seed{ 0 };
        Battlefield::BattleRandom blows{ 0 };
        std::vector<CombatObstacles::Sprite> missiles; // C7: in flight now
        // C16b: a siege's gate (COMBAT.md 30h), its art's frame count and its sprite in `obstacles` (-1 when its art did not load).
        CombatSiege::Gate gate;
        int32_t gateFrames{ 0 };
        int32_t gateSprite{ -1 };
        // S6 (COMBAT.md 28h): a summoned stack fades in (FUN_005F4010 -> FUN_0040F620: t_combat_object_fader, a step of its alpha every 75 ms,
        // FUN_006068B0) - the figure and when it began.
        std::map<int32_t, uint32_t> fadeIn;
        // S4e (COMBAT.md 28k): Quicksand's patches and Smoke's clouds on the field - their combat_actor art at an anchor cell (flat: on the ground).
        struct SpellObject
        {
            std::string resource;
            int32_t row{ 0 };
            int32_t col{ 0 };
            int32_t size{ 1 };
            bool flat{ false };
        };
        std::vector<SpellObject> spellObjects;
        static const AdvObject::Model * spellObjectModel( const std::string & resource )
        {
            const AdvActor::Model * actor = AdvActor::combatModel( resource );
            if ( actor == nullptr )
                return nullptr;
            for ( const char * wanted : { "walk", "wait", "" } )
                for ( const AdvActor::ActionGroup & group : actor->groups )
                    if ( *wanted == '\0' || group.name == wanted )
                        for ( int32_t facing = 0; facing < 8; ++facing )
                            if ( const AdvObject::Model * model = AdvActor::combatObjectModel( resource, group.name, facing ); model != nullptr && model->frameCount() > 0 )
                                return model;
            return nullptr;
        }
        std::vector<CombatObstacles::Sprite> spellObjectSprites() const
        {
            std::vector<CombatObstacles::Sprite> result;
            for ( const SpellObject & object : spellObjects )
                if ( const AdvObject::Model * model = spellObjectModel( object.resource ) ) {
                    CombatObstacles::Sprite sprite = CombatObstacles::standing( field, model, object.row, object.col, object.size );
                    sprite.flat = object.flat;
                    result.push_back( sprite );
                }
            return result;
        }
        int32_t fadeAlpha( const int32_t figure, const uint32_t timeMs ) const
        {
            const auto found = fadeIn.find( figure );
            if ( found == fadeIn.end() || timeMs >= found->second + 15 * 75 )
                return 15;
            return timeMs < found->second ? 0 : static_cast<int32_t>( ( timeMs - found->second ) / 75 );
        }

        BattleScene( const Game::CombatSetup & setup, const engine4heroes::Rect & sceneArea )
            : area( sceneArea )
        {
            // heroes4.exe seeds each battle with the CRT's rand() (FUN_0080DAF0); H4_BATTLE_SEED fixes it
            // for checks.
            seed = std::random_device{}();
            if ( const char * fixed = std::getenv( "H4_BATTLE_SEED" ) )
                seed = static_cast<uint32_t>( std::strtoul( fixed, nullptr, 10 ) );
            Battlefield::Site site;
            site.map = setup.map;
            site.level = setup.level;
            site.x = setup.row - 1;
            site.y = setup.col - 1;
            // C16a: a battle against a town, and its walls.
            site.town = setup.town;
            resultsAtTown = setup.town;
            site.castleFaction = setup.castleFaction;
            site.castleLevel = setup.castleLevel;
            // C16f (COMBAT.md 30l), FUN_0062AF00: a bridge battle lays battlefield_preset_map.bridge.normal.single (FUN_0062A240(3), "Bridge." +
            // "normal.single") over the field.
            site.bridge = ( setup.bridge || std::getenv( "H4_TEST_BRIDGE" ) != nullptr ) && !setup.atSea; // H4_TEST_BRIDGE=1: any battle on a bridge (tests)
            if ( site.bridge )
                site.presets.push_back( "battlefield_preset_map.bridge.normal.single.h4d" );
            // K9, FUN_0062AF00 / FUN_00628300: the ship decks - both sides aboard: the attacker's ship "<faction>.lower" and the defender's
            // "<faction>.upper"; one side: its ship's "<faction>.single". Ship alignment 0..5 life, order, death, chaos, nature, might
            // (🟡 6, a generic ship, taken as "neutral": FUN_00629C70's switch loads nothing for it).
            if ( setup.atSea ) {
                static constexpr std::array<const char *, 7> faction{ "life", "order", "death", "chaos", "nature", "might", "neutral" };
                const auto deck = []( const int32_t ship, const char * part ) {
                    return std::string( "battlefield_preset_map." ) + faction[static_cast<size_t>( std::clamp( ship, 0, 6 ) )] + "." + part + ".h4d";
                };
                if ( setup.attackerShip >= 0 && setup.defenderShip >= 0 ) {
                    // The defender's ship first: the attacker's, nearer the viewer, is painted over it and its boarding planks (mask 2) over the
                    // other's rail (🟡 the original's order of the two is not traced).
                    site.presets.push_back( deck( setup.defenderShip, "upper" ) );
                    site.presets.push_back( deck( setup.attackerShip, "lower" ) );
                }
                else
                    site.presets.push_back( deck( setup.attackerShip >= 0 ? setup.attackerShip : std::max( setup.defenderShip, 0 ), "single" ) );
                std::cout << "Ship battle on";
                for ( const std::string & name : site.presets )
                    std::cout << " " << name;
                std::cout << std::endl;
            }
            field = Battlefield::generate( site, seed );
            if ( !field.castle.empty() )
                std::cout << "Siege: castle level " << field.castle.level << " of faction " << field.castle.faction << ", " << field.castle.pieces.size()
                          << " pieces, castle row " << field.castle.row << ", gate " << field.castle.gateRow << "," << field.castle.gateCol << std::endl;
            std::cout << "Battlefield (seed " << seed << ")" << ( field.river ? ", with a river" : "" ) << ", shifted " << field.shiftX << "," << field.shiftY << ":";
            for ( size_t type = 0; type < field.cells.size(); ++type )
                if ( field.cells[type] > 0 )
                    std::cout << " " << field.cells[type] << "x terrain " << type;
            std::cout << std::endl;

            ground = Battlefield::render( field );
            const CombatObstacles::Placement placement = CombatObstacles::place( field, seed );
            int32_t missing = 0;
            obstacles = CombatObstacles::sprites( field, placement.obstacles, missing );
            obstacleList = placement.obstacles;
            // C16b (COMBAT.md 30h): the walls for the blows (FUN_00570350) and the gate. Its art stands still (frame 0, closed) until a
            // defender walks through or it falls.
            {
                std::vector<std::pair<int32_t, int32_t>> wallCells, gateCells;
                gate = CombatSiege::makeGate( field.castle, obstacleList );
                for ( const CombatObstacles::Obstacle & obstacle : obstacleList )
                    if ( obstacle.x16 >= 0 && ( obstacle.type == 36 || obstacle.type == 34 ) )
                        for ( const auto & cell : CombatObstacles::cellsOf( obstacle ) )
                            ( obstacle.type == 36 ? wallCells : gateCells ).push_back( cell );
                CombatSiege::setWalls( field.castle.level, wallCells, gateCells );
                CombatSiege::setFront( field.castle.front );
                CombatSiege::setTowers( field.castle ); // C16d: the archer towers (none outside a castle)
                if ( gate.exists() ) {
                    const AdvObject::Model * art = CombatObstacles::objectModel( CombatSiege::gateArt( gate ) );
                    gateFrames = art != nullptr ? art->frameCount() : 0;
                    gateSprite = missing == 0 ? gate.obstacle : -1;
                    if ( gateSprite >= 0 )
                        obstacles[static_cast<size_t>( gateSprite )].frame = 0;
                    std::cout << "Siege gate: " << gate.hitPoints << " hit points, " << gateFrames << " frames" << std::endl;
                }
            }
            static constexpr std::array<int32_t, 19> familyOf{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 4, 5, 1, 1, 1, 4, 4, 1, 1 };
            // K9: a sea battle's grid takes water's colours (FUN_00588B60).
            family = setup.atSea ? 0 : setup.terrain >= 0 && setup.terrain < 19 ? familyOf[static_cast<size_t>( setup.terrain )] : 1;
            std::cout << "Obstacles: " << placement.obstacles.size() << " (" << placement.placed << " placed, " << placement.clearedForPassage << " cleared in "
                      << placement.passages << " passages" << ( missing > 0 ? ", " + std::to_string( missing ) + " models missing" : std::string() ) << ")" << std::endl;

            {
                Game::CombatSetup placed = setup;
                placed.bridge = site.bridge; // C16f: H4_TEST_BRIDGE too
                armies = CombatArmies::place( placed, placement.obstacles, seed );
            }
            // The stacks' ids (+0xA30, from the battlefield's counter +0x438; 🟡 counted from 1 in placing order),
            // which the blows' draws are keyed by with the counter less one as the modulus.
            for ( size_t i = 0; i < armies.figures.size(); ++i ) {
                armies.figures[i].id = static_cast<int32_t>( i ) + 1;
                // C7: the shots a shooter brings (table.creatures Shots, creature +0xBC).
                if ( const Game::Town::CreatureInfo * creature = armies.figures[i].stack.hero ? nullptr : Game::Town::creatureInfoById( armies.figures[i].stack.creature ) )
                    armies.figures[i].shots = armies.figures[i].stack.ranged ? creature->shots : 0;
                // C11a, FUN_0072A2F0: a hero shoots with Archery - 12 shots, 24 from Master.
                if ( armies.figures[i].stack.hero && armies.figures[i].stack.archery >= 0 )
                    armies.figures[i].shots = armies.figures[i].stack.archery > 3 ? 24 : 12;
                // C10d: block's chance, stone skin, spell points.
                CombatEffects::prepare( armies.figures[i] );
            }
            // C11b, COMBAT.md 20: a hero's Tactics, Offense, Defense and Leadership reach every other stack of its side.
            // Headless: H4_COMBAT_SKILLS=<tactics>,<offense>,<defense>,<leadership> (masteries 0..4, -1 none) gives the heroes those.
            // K9: an optional fifth, Seamanship.
            if ( const char * skills = std::getenv( "H4_COMBAT_SKILLS" ) ) {
                int32_t values[5]{ -1, -1, -1, -1, -1 };
                std::sscanf( skills, "%d,%d,%d,%d,%d", &values[0], &values[1], &values[2], &values[3], &values[4] );
                for ( CombatArmies::Figure & hero : armies.figures )
                    if ( hero.stack.hero ) {
                        hero.stack.tactics = values[0];
                        hero.stack.offense = values[1];
                        hero.stack.defense = values[2];
                        hero.stack.leadership = values[3];
                        hero.stack.seamanship = values[4];
                    }
            }
            // K2 headless: H4_COMBAT_HEROSKILLS=<melee>,<archery>,<magic resistance> (masteries 0..4, -1 none) gives the heroes those, with
            // Archery's shots.
            if ( const char * skills = std::getenv( "H4_COMBAT_HEROSKILLS" ) ) {
                int32_t values[3]{ -1, -1, -1 };
                std::sscanf( skills, "%d,%d,%d", &values[0], &values[1], &values[2] );
                for ( CombatArmies::Figure & hero : armies.figures )
                    if ( hero.stack.hero ) {
                        hero.stack.melee = values[0];
                        hero.stack.archery = values[1];
                        hero.stack.resistance = values[2];
                        hero.stack.ranged = values[1] >= 0;
                        hero.shots = values[1] < 0 ? 0 : values[1] > 3 ? 24 : 12;
                    }
            }
            // L1: Leadership's morale and luck are the best hero's (FUN_005F12F0 keeps the best influence), not the sum.
            std::vector<int32_t> bestLeadership( armies.figures.size(), 0 );
            for ( const CombatArmies::Figure & lead : armies.figures ) {
                if ( !lead.stack.hero )
                    continue;
                // K9, FUN_00731930 / FUN_00731970 / FUN_007319B0 / FUN_007319F0 (the battle's +0x36C as their flag): at sea Defense,
                // Offense and both of Tactics' values take Seamanship's mastery when it is higher; Leadership (FUN_00731A30) has no sea variant.
                const auto sea = [&]( const int32_t mastery ) { return setup.atSea ? std::max( mastery, lead.stack.seamanship ) : mastery; };
                const auto at = []( const int32_t mastery ) { return std::clamp( mastery, -1, 4 ) + 1; };
                static constexpr std::array<int32_t, 6> percent{ 0, 10, 20, 30, 40, 50 }; // 0x00988F74 / 0x00988F8C
                static constexpr std::array<int32_t, 6> speed{ 0, 1, 2, 3, 4, 5 }; // 0x00988FA4
                static constexpr std::array<int32_t, 6> movement{ 0, 300, 450, 600, 750, 900 }; // 0x00988FD4
                static constexpr std::array<int32_t, 6> leadership{ 0, 1, 2, 3, 4, 5 }; // 0x00988FEC
                for ( CombatArmies::Figure & figure : armies.figures ) {
                    if ( figure.side != lead.side || figure.stack.hero )
                        continue;
                    figure.stack.attackPercent = std::max( figure.stack.attackPercent, percent[static_cast<size_t>( at( sea( lead.stack.offense ) ) )] );
                    figure.stack.defensePercent = std::max( figure.stack.defensePercent, percent[static_cast<size_t>( at( sea( lead.stack.defense ) ) )] );
                    figure.stack.speed += speed[static_cast<size_t>( at( sea( lead.stack.tactics ) ) )];
                    figure.stack.movement += movement[static_cast<size_t>( at( sea( lead.stack.tactics ) ) )];
                    int32_t & best = bestLeadership[static_cast<size_t>( &figure - armies.figures.data() )];
                    best = std::max( best, leadership[static_cast<size_t>( at( lead.stack.leadership ) )] );
                }
            }
            for ( size_t i = 0; i < armies.figures.size(); ++i ) {
                armies.figures[i].stack.morale += bestLeadership[i];
                armies.figures[i].stack.luck += bestLeadership[i];
            }
            // L2, FUN_005F12F0: the best of the side's heroes' worn artifacts' luck and morale - a hero's own (FUN_00725AF0 /
            // FUN_00725B10) and the other heroes' influences (their target 3 / 4 records, FUN_005CFFD0) - added to the Leadership term.
            for ( CombatArmies::Figure & figure : armies.figures ) {
                int32_t luck = 0, morale = 0;
                for ( const CombatArmies::Figure & lead : armies.figures )
                    if ( lead.stack.hero && lead.side == figure.side ) {
                        luck = std::max( luck, lead.stack.artifactLuck );
                        morale = std::max( morale, lead.stack.artifactMorale );
                    }
                figure.stack.luck += luck;
                figure.stack.morale += morale;
            }
            // I3, FUN_005F12F0 (ARTIFACTS.md 5d): the rest of the influences (FUN_005CFFD0 / FUN_005D02D0, the filter FUN_005CFF30) - per
            // field the best of the side's heroes, added to the skills' term: offense % (8, at sea also 39), defense % (10, and 39),
            // speed (42), combat movement (5), magic resistance (23). The enemy heroes' records give no such numbers (only spells and
            // abilities), so only the side's own are asked.
            for ( CombatArmies::Figure & figure : armies.figures ) {
                Game::ArtifactEffects::Influence best;
                for ( const CombatArmies::Figure & lead : armies.figures ) {
                    if ( !lead.stack.hero || lead.side != figure.side )
                        continue;
                    const Game::ArtifactEffects::Influence from = Game::ArtifactEffects::influence( lead.stack.equipped, true, figure.stack.hero, setup.atSea );
                    best.offense = std::max( best.offense, from.offense );
                    best.defense = std::max( best.defense, from.defense );
                    best.speed = std::max( best.speed, from.speed );
                    best.movement = std::max( best.movement, from.movement );
                    best.resistance = std::max( best.resistance, from.resistance );
                }
                figure.stack.attackPercent += best.offense;
                figure.stack.defensePercent += best.defense;
                figure.stack.speed += best.speed;
                figure.stack.movement += best.movement;
                figure.stack.resistancePercent = best.resistance;
            }
            // ARTIFACTS.md 8b: the rest of what heroes' worn artifacts (and whole sets) give in battle. A hero's own (FUN_005D09D0 as it is
            // placed, FUN_005EB4A0; target 0 / 5): its abilities for good (+0xA70 / +0xB0C), its lasting spells (vtable +0x80, kind 43) and
            // the cast-once ones with their power (FUN_0062DF10's visitor, kind 58: the Angelfeather Cloak's Heavenly Shield 300), immunities
            // (kind 17), the losses cancelled (kind 15, +0xA6C) and its own combat movement (kind 5, +0xA10). Every hero's influence on every
            // other stack, friend or enemy (FUN_005D0660 -> FUN_005F12F0, the filter FUN_005CFF30): abilities, lasting spells (the shields'
            // wards on the troops, the Fizbin's Misfortune on the enemy), immunities and the creature casters' cost (kind 47 target 3).
            for ( CombatArmies::Figure & figure : armies.figures ) {
                Game::ArtifactEffects::Grants all;
                const auto merge = [&all]( const Game::ArtifactEffects::Grants & from ) {
                    all.abilities.insert( from.abilities.begin(), from.abilities.end() );
                    all.immunities.insert( from.immunities.begin(), from.immunities.end() );
                    all.spells.insert( all.spells.end(), from.spells.begin(), from.spells.end() );
                    all.spellCostPercent = std::min( all.spellCostPercent, from.spellCostPercent );
                };
                if ( figure.stack.hero ) {
                    const Game::ArtifactEffects::Grants own = Game::ArtifactEffects::ownGrants( figure.stack.equipped );
                    merge( own );
                    figure.stack.movement += own.movement;
                    figure.stack.lossesBlocked = own.firstLossesBlocked;
                }
                for ( const CombatArmies::Figure & lead : armies.figures )
                    if ( lead.stack.hero && &lead != &figure )
                        merge( Game::ArtifactEffects::influenceGrants( lead.stack.equipped, lead.side == figure.side, figure.stack.hero ) );
                figure.stack.artifactAbilities = all.abilities;
                figure.stack.immunities = all.immunities;
                figure.stack.spellCostPercent = all.spellCostPercent;
                for ( const auto & [spell, power] : all.spells ) {
                    if ( figure.hasEffect( spell ) || !CombatEffects::canAffect( figure, spell ) )
                        continue;
                    CombatEffects::add( figure, spell, false, power );
                    for ( CombatArmies::Figure::SpellEffect & effect : figure.effects )
                        if ( effect.spell == spell )
                            effect.turns = -1; // for the whole battle (never counted down)
                }
            }
            // L1, 0x005EB86C .. 0x005EB88E (COMBAT.md 17a): every combat creature's morale adds its army's alignment morale
            // (FUN_00640310) - +1 for an army of one alignment, less for mixed ones and undead in the army.
            for ( int32_t side = 0; side < 2; ++side ) {
                std::array<int32_t, 7> present{ -1, -1, -1, -1, -1, -1, -1 };
                bool anyUndead = false;
                const auto alignmentOf = []( const CombatArmies::Figure & figure ) {
                    return figure.stack.hero ? figure.stack.alignment : Game::Charm::creatureAlignment( figure.stack.creature );
                };
                for ( const CombatArmies::Figure & figure : armies.figures ) {
                    if ( figure.side != side || figure.stack.count <= 0 )
                        continue;
                    const int32_t a = alignmentOf( figure );
                    if ( a >= 0 && a < 6 )
                        present[static_cast<size_t>( a )] = a; // one entry per alignment: only which are there counts
                    if ( !figure.stack.hero )
                        for ( const char * ability : Game::creatureAbilityKeywords( figure.stack.creature ) )
                            anyUndead = anyUndead || std::string( ability ) == "undead";
                }
                for ( CombatArmies::Figure & figure : armies.figures )
                    if ( figure.side == side && figure.stack.count > 0 )
                        figure.stack.morale += Game::alignmentMorale( present, anyUndead, alignmentOf( figure ) );
            }
            // Headless (H4_COMBAT_SHOT): each stack's morale and luck as the battle starts.
            if ( std::getenv( "H4_COMBAT_SHOT" ) != nullptr )
                for ( const CombatArmies::Figure & figure : armies.figures ) {
                    std::cout << "Battle start: side " << figure.side << ( figure.stack.hero ? " hero" : " creature " + std::to_string( figure.stack.creature ) )
                              << " morale " << figure.stack.morale << " luck " << figure.stack.luck;
                    // I3: the artifacts' terms - a hero's numbers, every stack's percents, speed and movement.
                    CombatMelee::Numbers numbers;
                    if ( figure.stack.hero && CombatMelee::numbers( figure, numbers ) )
                        std::cout << " attack " << numbers.attack << "/" << numbers.rangedAttack << " defense " << numbers.defenseMultiplier << "/"
                                  << numbers.rangedDefenseMultiplier << " hp " << numbers.hitPoints << " damage " << numbers.damageLow << "-" << numbers.damageHigh;
                    std::cout << " offense% " << figure.stack.attackPercent << " defense% " << figure.stack.defensePercent << " resistance% "
                              << figure.stack.resistancePercent << " speed " << figure.stack.speed << " movement " << figure.stack.movement << std::endl;
                }
            // K9: at sea a sea_bonus creature (ability 0x3A, pirates) gets +2 speed (FUN_005EDA70), +600 movement (FUN_005EFBA0) and
            // x 1.5 attack and defense (FUN_005EE170 / FUN_005F1ED0), before the spells' changes and halvings.
            if ( setup.atSea )
                for ( CombatArmies::Figure & figure : armies.figures )
                    if ( !figure.stack.hero && CombatMelee::hasAbility( figure, "sea_bonus" ) ) {
                        figure.seaBonus = true;
                        figure.stack.speed += 2;
                        figure.stack.movement += 600;
                    }
            // K9 headless: H4_COMBAT_CONNECTED prints whether the first attacker's anchor reaches the first defender's over unblocked cells
            // (single cells, no movement limit) - a ship battle's boarding planks join the two decks.
            if ( std::getenv( "H4_COMBAT_CONNECTED" ) != nullptr && armies.figures.size() >= 2 ) {
                std::set<std::pair<int32_t, int32_t>> seen;
                std::deque<std::pair<int32_t, int32_t>> queue;
                const CombatArmies::Figure & from = armies.figures.front();
                const auto to = std::find_if( armies.figures.begin(), armies.figures.end(), []( const CombatArmies::Figure & f ) { return f.side == 1; } );
                queue.emplace_back( from.row, from.col );
                seen.insert( queue.front() );
                bool reached = false;
                while ( !queue.empty() && to != armies.figures.end() ) {
                    const auto [r, c] = queue.front();
                    queue.pop_front();
                    if ( r == to->row && c == to->col ) {
                        reached = true;
                        break;
                    }
                    for ( const auto & [dr, dc] : { std::pair<int32_t, int32_t>{ 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } } )
                        if ( CombatObstacles::insideGrid( r + dr, c + dc ) && !CombatObstacles::edgeCell( r + dr, c + dc ) && seen.insert( { r + dr, c + dc } ).second )
                            queue.emplace_back( r + dr, c + dc );
                }
                std::cout << "Connected: " << ( reached ? "yes" : "no" ) << " (" << seen.size() << " cells reached)" << std::endl;
            }
            blows = Battlefield::BattleRandom( seed, static_cast<uint32_t>( armies.figures.size() ) );
            for ( const CombatArmies::Figure & figure : armies.figures )
                std::cout << "  " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": "
                          << ( figure.stack.hero ? std::string( "hero" ) : std::to_string( figure.stack.count ) + "x#" + std::to_string( figure.stack.creature ) )
                          << " (" << figure.stack.figure << ", size " << figure.size << ") at " << figure.row << "," << figure.col << ( figure.raised ? " (on a tower, " + std::to_string( figure.raise ) + " px up)" : std::string() )
                          << ( figure.model == nullptr ? ", no art" : "" ) << std::endl;
        }

        // The frame each sprite shows at `timeMs`, to tell when the scene must be drawn again.
        std::vector<int32_t> frames( const uint32_t timeMs ) const
        {
            std::vector<int32_t> result;
            for ( const CombatObstacles::Sprite & sprite : CombatArmies::sprites( field, armies ) )
                result.push_back( sprite.frame >= 0 ? sprite.frame : sprite.model->frameCount() > 1 ? sprite.model->frameAt( timeMs, sprite.phase ) : 0 );
            // The acting stack's label animates too.
            for ( const CombatArmies::Figure & figure : armies.figures )
                if ( figure.active )
                    result.push_back( static_cast<int32_t>( timeMs / 100 ) );
            for ( const auto & [figure, start] : fadeIn )
                result.push_back( fadeAlpha( figure, timeMs ) );
            for ( const CombatObstacles::Sprite & sprite : spellObjectSprites() )
                result.push_back( sprite.model->frameCount() > 1 ? sprite.model->frameAt( timeMs, sprite.phase ) : 0 );
            return result;
        }

        engine4heroes::Image render( const uint32_t timeMs ) const
        {
            TerrainRaster::Surface surface = ground;
            if ( showGrid )
                CombatTurns::drawGrid( surface, field, family );
            if ( showShading )
                CombatTurns::drawShading( surface, field, armies, reach );
            std::vector<CombatObstacles::Sprite> sprites = obstacles;
            for ( CombatObstacles::Sprite figure : CombatArmies::sprites( field, armies ) ) {
                figure.alpha = std::min( figure.alpha, fadeAlpha( figure.owner, timeMs ) ); // S6: a summoned stack fading in
                if ( figure.alpha > 0 )
                    sprites.push_back( figure );
            }
            for ( const CombatObstacles::Sprite & missile : missiles )
                sprites.push_back( missile );
            for ( const CombatObstacles::Sprite & object : spellObjectSprites() )
                sprites.push_back( object );
            // FUN_005764B0 / FUN_00576660: an obstacle or figure drawn in front of a targeted stack whose picture covers the
            // target's (within 15 px at the right and top) is drawn at alpha 8 of 15.
            std::vector<std::array<int32_t, 5>> targets; // left, top, right, bottom, depth
            for ( const CombatObstacles::Sprite & sprite : sprites )
                if ( sprite.owner >= 0 && armies.figures[static_cast<size_t>( sprite.owner )].targeted ) {
                    std::array<int32_t, 5> rect{ 0, 0, 0, 0, sprite.depth };
                    if ( CombatObstacles::bounds( sprite, timeMs, rect[0], rect[1], rect[2], rect[3] ) )
                        targets.push_back( rect );
                }
            if ( !targets.empty() )
                for ( CombatObstacles::Sprite & sprite : sprites ) {
                    int32_t left = 0, top = 0, right = 0, bottom = 0;
                    if ( sprite.flat || ( sprite.owner >= 0 && armies.figures[static_cast<size_t>( sprite.owner )].targeted )
                         || !CombatObstacles::bounds( sprite, timeMs, left, top, right, bottom ) )
                        continue;
                    for ( const auto & target : targets )
                        if ( sprite.depth > target[4] && left <= target[0] && target[2] <= right + 15 && top - 15 <= target[1] && target[3] <= bottom ) {
                            sprite.alpha = 8;
                            break;
                        }
                }
            CombatObstacles::drawSprites( surface, std::move( sprites ), timeMs );
            if ( area.width > 0 && area.height > 0 && ( area.width != surface.width || area.height != surface.height ) ) {
                TerrainRaster::Surface shrunk;
                shrunk.resize( area.width, area.height );
                Battlefield::downscale( surface, shrunk );
                surface = std::move( shrunk );
            }
            engine4heroes::Image image( surface.width, surface.height );
            uint32_t * out = image.image();
            for ( size_t i = 0; i < surface.pixels.size(); ++i )
                out[i] = TerrainRaster::rgb565ToImagePixel( surface.pixels[i] );
            // 🟡 The labels go on the shrunk field unshrunk (heroes4.exe shrinks them with it).
            CombatArmies::drawLabels( image, field, armies, 0, 0, static_cast<double>( surface.width ) / Battlefield::fieldWidth,
                                      static_cast<double>( surface.height ) / Battlefield::fieldHeight, timeMs );
            return image;
        }
    };

    // FUN_005798C0: what surrendering costs a side (COMBAT.md 15a) - every living creature's gold cost (traits +0x78) x its
    // count, (level + 1) x 500 a hero (FUN_00731BE0), times the better of its heroes' Charm (90 80 75 70 65 %, the table at
    // 0x009946C4) and Diplomacy (80 70 60 55 50 %, 0x009946DC) - 100 % without either - truncated.
    int32_t surrenderCost( const CombatArmies::Armies & armies, const int32_t side )
    {
        static constexpr std::array<int32_t, 6> charmPercent{ 100, 90, 80, 75, 70, 65 };
        static constexpr std::array<int32_t, 6> diplomacyPercent{ 100, 80, 70, 60, 55, 50 };
        int32_t total = 0;
        int32_t charm = -1;
        int32_t diplomacy = -1;
        for ( const CombatArmies::Figure & figure : armies.figures ) {
            if ( figure.side != side )
                continue;
            if ( figure.stack.hero ) {
                total += ( figure.stack.level + 1 ) * 500;
                charm = std::max( charm, figure.stack.charm );
                diplomacy = std::max( diplomacy, figure.stack.diplomacy );
            }
            else if ( figure.stack.count > 0 ) {
                if ( const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( figure.stack.creature ) )
                    total += info->cost[0] * figure.stack.count;
            }
        }
        const int32_t percent = std::min( charmPercent[static_cast<size_t>( std::clamp( charm, -1, 4 ) + 1 )],
                                          diplomacyPercent[static_cast<size_t>( std::clamp( diplomacy, -1, 4 ) + 1 )] );
        return static_cast<int32_t>( static_cast<double>( static_cast<float>( total ) * static_cast<float>( percent ) ) * 0.01 );
    }

    std::string replaceAll( std::string text, const std::string & token, const std::string & value )
    {
        for ( size_t at = text.find( token ); at != std::string::npos; at = text.find( token, at + value.size() ) )
            text.replace( at, token.size(), value );
        return text;
    }

    // The creature panel's action message (C8, C10b, C10c): a strings.text key, "=<text>" shown as it is (a spell's name), or
    // "cause_effect:<spell name>" - combat_action.cause_effect with the spell's name in it (FUN_00554320).
    std::string actionText( const std::string & key )
    {
        if ( key.rfind( '=', 0 ) == 0 )
            return key.substr( 1 );
        static const std::string causeEffect = "cause_effect:";
        if ( key.rfind( causeEffect, 0 ) == 0 ) {
            const std::string name = key.substr( causeEffect.size() );
            std::string text = Game::Town::stringsText( "combat_action.cause_effect" );
            for ( const char * token : { "%spell_name", "%Spell_Name", "%Spell_name", "%Spell", "%spell" } )
                text = replaceAll( text, token, name );
            return text.empty() ? name : text;
        }
        return Game::Town::stringsText( key );
    }

    void logArmy( const char * side, const Game::CombatArmy & army )
    {
        std::cout << "  " << side << ": " << army.name << " (player " << static_cast<int>( army.player ) << ( army.hero ? ", with a hero" : "" ) << ")";
        for ( const auto & [creature, count] : army.creatures )
            std::cout << " " << count << "x#" << creature;
        std::cout << std::endl;
    }
}

namespace Game
{
    CombatOutcome showCombatScreen( const CombatSetup & givenSetup, CombatReport * report )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        Game::WindowBackdropPause stillBackdrop; // the battle covers the adventure map

        // K9 headless: H4_COMBAT_SEA=<attacker ship>,<defender ship> (alignments, -1 not aboard) makes any battle a ship battle.
        CombatSetup seaSetup = givenSetup;
        if ( const char * sea = std::getenv( "H4_COMBAT_SEA" ) ) {
            seaSetup.attackerShip = 6;
            seaSetup.defenderShip = -1;
            std::sscanf( sea, "%d,%d", &seaSetup.attackerShip, &seaSetup.defenderShip );
            seaSetup.atSea = seaSetup.attackerShip >= 0 || seaSetup.defenderShip >= 0;
        }
        const CombatSetup & setup = seaSetup;

        std::cout << "Battle on terrain " << setup.terrain << ( setup.atSea ? " at sea" : "" ) << ":" << std::endl;
        logArmy( "attacker", setup.attacker );
        logArmy( "defender", setup.defender );

        const CombatLayout layout = loadCombatLayout( display.width() );
        if ( layout.width == 0 ) {
            std::cout << "layers.combat.* not found: no battle screen" << std::endl;
            return CombatOutcome::LEFT;
        }

        // The battle starts with combat.start (heroes4.exe's adventure sound 0x20) and one of the six
        // combat tracks at random (FUN_0062B6A0: rand() % 6); the map's music comes back afterwards.
        const AudioManager::MusicRestorer restoreMusic;
        AudioManager::setAmbientSounds( {} );
        // C14b: Quick Combat (the game setting, or H4_COMBAT_QUICK=1) settles the battle at once with the computer's rule and shows only its results - no screen, no music.
        // C17: or this battle was asked to be quick ("Use Quick Combat" when the enemy turns to flee).
        const bool quick = std::getenv( "H4_COMBAT_QUICK" ) != nullptr || setup.quick
                           || ( Configuration::instance().isQuickCombatEnabled() && std::getenv( "H4_COMBAT_SHOT" ) == nullptr );
        if ( !quick ) {
            AudioManager::PlaySound( AudioId::COMBAT_START );
            AudioManager::PlayMusicAsync( AudioId::COMBAT_MUSIC_1 + std::rand() % 6, Music::PlaybackMode::REWIND_AND_PLAY_INFINITE );
        }
        // S6: the stacks' and spells' sounds - none for a quick battle or a headless run; the walk loop stopped when the battle is left.
        struct BattleSounds
        {
            explicit BattleSounds( const bool mute )
            {
                CombatSounds::setMuted( mute );
                CombatTurns::setQuicksand( {} ); // S4e: no Quicksand or Smoke from an earlier battle
                CombatMelee::setSmokeClouds( {} );
            }
            ~BattleSounds()
            {
                CombatTurns::setQuicksand( {} );
                CombatMelee::setSmokeClouds( {} );
                AudioManager::stopMoveSound();
                CombatSounds::setMuted( false );
            }
        } battleSounds( quick || std::getenv( "H4_COMBAT_SHOT" ) != nullptr );

        const auto buttonAt = [&layout]( const std::string & marker ) -> const PanelButton * {
            for ( const PanelButton & b : layout.buttons )
                if ( b.marker == marker )
                    return &b;
            return nullptr;
        };
        BattleScene scene( setup, layout.battlefield );
        // C12a: what the battle left, handed back with its outcome.
        const auto finish = [&]( const CombatOutcome outcome ) {
            if ( report != nullptr ) {
                *report = CombatReport{};
                report->outcome = outcome;
                report->town = scene.armies.sides[0].retreatTown;
                if ( outcome == CombatOutcome::SURRENDERED )
                    report->goldPaid = surrenderCost( scene.armies, 0 );
                // C17e: the enemy's surrender pays the played side; its army goes to its own town.
                if ( outcome == CombatOutcome::ENEMY_SURRENDERED )
                    report->goldPaid = surrenderCost( scene.armies, 1 );
                if ( outcome == CombatOutcome::ENEMY_SURRENDERED || outcome == CombatOutcome::ENEMY_RETREATED )
                    report->town = scene.armies.sides[1].retreatTown;
                for ( const CombatArmies::Figure & figure : scene.armies.figures ) {
                    if ( figure.slot < 0 || figure.slot >= 7 )
                        continue;
                    // S5: Animate Dead's raised vanish with the battle.
                    report->left[static_cast<size_t>( figure.side )][static_cast<size_t>( figure.slot )] = std::max( 0, figure.stack.count - figure.vanishing );
                    report->creature[static_cast<size_t>( figure.side )][static_cast<size_t>( figure.slot )] = figure.stack.hero ? -1 : figure.stack.creature;
                    report->lost[static_cast<size_t>( figure.side )][static_cast<size_t>( figure.slot )] = std::max( 0, figure.startCount - std::max( 0, figure.stack.count - figure.vanishing ) );
                    report->wounds[static_cast<size_t>( figure.side )][static_cast<size_t>( figure.slot )] = std::max( 0, figure.wounds );
                    report->potionsDrunk[static_cast<size_t>( figure.side )][static_cast<size_t>( figure.slot )] = figure.stack.potionsDrunk;
                    report->angelOnMember[static_cast<size_t>( figure.side )][static_cast<size_t>( figure.slot )] = figure.angelOnMember;
                }
            }
            return outcome;
        };
        // C8b: the Options dialog's choices last from battle to battle (🟡 heroes4.exe keeps them in its settings).
        static Game::CombatOptions combatOptions;
        scene.showShading = combatOptions.movementShadow;
        scene.showGrid = combatOptions.grid;
        // FUN_00632CF0 / FUN_0057A5B0: Retreat needs a hero of the side (else no_heroes.misc) and a town to go to (else
        // no_town_after_retreat.combat), then asks wish_to_retreat.combat with %town_name. 🟡 The other refusals (a town
        // under siege, too close, a script's override) come from the map's battle record and are not built yet.
        // ARTIFACTS.md 8b, FUN_00579BD0 (first in both FUN_0057A5B0 and FUN_0057B1F0): while any hero in the battle - either side - wears an
        // artifact with kind 36 (the Shackles of War), neither side may retreat or surrender: shackles_prevent_retreat.misc with its name.
        const auto shackled = [&]() -> std::string {
            for ( const CombatArmies::Figure & figure : scene.armies.figures )
                if ( figure.stack.hero && figure.stack.count > 0 )
                    for ( const std::string & artifact : figure.stack.equipped )
                        for ( const Game::ArtifactEffects::Effect & effect : Game::ArtifactEffects::of( artifact ) )
                            if ( !artifact.empty() && effect.type == Game::ArtifactEffects::NO_RETREAT )
                                return replaceAll( replaceAll( Game::Town::stringsText( "shackles_prevent_retreat.misc" ), "%hero_name", figure.stack.heroName ),
                                                   "%an_artifact", Game::artifactDisplayName( artifact, true ) );
            return {};
        };
        const auto askRetreat = [&]() {
            const Game::CombatArmy & side = scene.armies.sides[0];
            const bool hero = std::any_of( scene.armies.figures.begin(), scene.armies.figures.end(),
                                           []( const CombatArmies::Figure & f ) { return f.side == 0 && f.stack.hero; } );
            std::string refusal;
            // C16e (COMBAT.md 30k): the record's status first (FUN_0057A5B0) - 3 the town's defender, 4 blocked, 5 held by the enemy, 6 too close, 7 none.
            static constexpr std::array<const char *, 8> statusText{ "", "", "", "no_retreat_from_town.combat", "town_blocked_retreat.combat",
                                                                     "town_blocked_by_enemy_retreat.combat", "town_too_close.combat", "no_town_after_retreat.combat" };
            if ( const std::string shackles = shackled(); !shackles.empty() )
                refusal = shackles;
            else if ( side.retreatStatus >= 3 && side.retreatStatus <= 7 )
                refusal = Game::Town::stringsText( statusText[static_cast<size_t>( side.retreatStatus )] );
            else if ( !hero )
                refusal = Game::Town::stringsText( "no_heroes.misc" );
            else if ( side.retreatTown.empty() )
                refusal = Game::Town::stringsText( "no_town_after_retreat.combat" );
            if ( !refusal.empty() ) {
                std::cout << "  cannot retreat: " << refusal << std::endl;
                if ( std::getenv( "H4_AUTO_YES" ) == nullptr )
                    Game::showAdventureMessage( "", refusal, {} );
                return false;
            }
            const std::string question = replaceAll( Game::Town::stringsText( "wish_to_retreat.combat" ), "%town_name", side.retreatTown );
            std::cout << "  Question: " << question << std::endl;
            const bool yes = std::getenv( "H4_AUTO_YES" ) != nullptr || Game::askAdventureQuestion( "", question );
            std::cout << "  retreat to " << side.retreatTown << ( yes ? ": yes" : ": no" ) << std::endl;
            return yes;
        };
        // FUN_00632E80 / FUN_0057B1F0: Surrender is refused against neutral creatures and without a town to go to, and when
        // the cost (FUN_005798C0) is more than the player's gold (insufficient_gold.combat); otherwise wish_to_surrender.combat
        // with %surrender_cost and %town_name.
        const auto askSurrender = [&]() {
            const Game::CombatArmy & side = scene.armies.sides[0];
            const int32_t cost = surrenderCost( scene.armies, 0 );
            std::string refusal;
            // C16e: FUN_0057B1F0's status - 3 against neutrals, 4 blocked, 5 held by the enemy, 6 too close, 7 none.
            static constexpr std::array<const char *, 8> statusText{ "", "", "", "no_surrender_to_neutral.combat", "town_blocked_surrender.combat",
                                                                     "town_blocked_by_enemy_surrender.combat", "town_too_close.combat", "no_town_after_surrender.combat" };
            if ( const std::string shackles = shackled(); !shackles.empty() )
                refusal = shackles;
            else if ( scene.armies.sides[1].player >= 6 )
                refusal = Game::Town::stringsText( "no_surrender_to_neutral.combat" );
            else if ( side.surrenderStatus >= 4 && side.surrenderStatus <= 7 )
                refusal = Game::Town::stringsText( statusText[static_cast<size_t>( side.surrenderStatus )] );
            else if ( side.retreatTown.empty() )
                refusal = Game::Town::stringsText( "no_town_after_surrender.combat" );
            else if ( cost > side.gold )
                refusal = Game::Town::stringsText( "insufficient_gold.combat" );
            if ( !refusal.empty() ) {
                std::cout << "  cannot surrender (cost " << cost << ", gold " << side.gold << "): " << refusal << std::endl;
                if ( std::getenv( "H4_AUTO_YES" ) == nullptr )
                    Game::showAdventureMessage( "", refusal, {} );
                return false;
            }
            const std::string question = replaceAll( replaceAll( Game::Town::stringsText( "wish_to_surrender.combat" ), "%surrender_cost", std::to_string( cost ) ),
                                                     "%town_name", side.retreatTown );
            std::cout << "  Question: " << question << std::endl;
            const bool yes = std::getenv( "H4_AUTO_YES" ) != nullptr || Game::askAdventureQuestion( "", question );
            std::cout << "  surrender for " << cost << " gold to " << side.retreatTown << ( yes ? ": yes" : ": no" ) << std::endl;
            return yes;
        };
        // The figures' animations run on the battle's clock (heroes4.exe: timeGetTime()).
        const auto start = std::chrono::steady_clock::now();
        const auto clock = [&start]() {
            return static_cast<uint32_t>( std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - start ).count() );
        };

        // C5: whose turn it is (COMBAT.md 11a). The played side is the attacker; the computer's stacks pass
        // their turn until the battle AI (C13).
        int32_t lastSide = 1; // FUN_00561150
        int32_t round = 1;
        int32_t acting = -1;
        uint32_t computerUntil = 0;
        CombatTurns::Walk walk;
        // C6: a blow - the enemy stack the walk ends at (-1: none) and the exchange playing.
        int32_t attackTarget = -1;
        CombatMelee::Exchange exchange;
        size_t exchangeLogged = 0;
        size_t numbersShown = 0; // C8d / C10a: how many of the exchange's losses have their floating numbers up
        // COMBAT.md 18l: the spell animations playing over stacks, and how many of the exchange's are up already.
        struct PlayingSpell
        {
            int32_t figure{ -1 };
            const SpellArt * art{ nullptr };
            uint32_t start{ 0 };
        };
        std::vector<PlayingSpell> playingSpells;
        size_t spellAnimsShown = 0;
        std::vector<CombatMelee::Place> attackPlaces; // where the acting stack can strike `attackPlacesFor` from
        int32_t attackPlacesFor = -1;
        // C9: the morale messages to show (figure, strings.text key), and a stack frozen in bad morale playing its fidget
        // until `moralePauseUntil` before the next stack is picked (FUN_005F3710 / FUN_005F32A0; 🟡 1 s here). Headless
        // checks skip the pause.
        std::vector<std::pair<int32_t, std::string>> moraleEvents;
        uint32_t moralePauseUntil = 0;
        int32_t frozenFigure = -1;
        const bool instantMorale = quick || std::getenv( "H4_COMBAT_SHOT" ) != nullptr;
        // Headless check: H4_COMBAT_MORALE=<attacker morale>,<attacker luck>,<defender morale>,<defender luck> gives every stack
        // of each side those values (C9).
        if ( const char * values = std::getenv( "H4_COMBAT_MORALE" ) ) {
            std::array<int32_t, 4> v{};
            std::sscanf( values, "%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3] );
            for ( CombatArmies::Figure & figure : scene.armies.figures ) {
                figure.stack.morale = v[static_cast<size_t>( figure.side * 2 )];
                figure.stack.luck = v[static_cast<size_t>( figure.side * 2 + 1 )];
            }
        }
        // FUN_005ED400 at the start: the first round's morale rolls.
        CombatTurns::newRound( scene.armies, scene.blows );
        // C10c (COMBAT.md 18f): an exchange that is the acting stack's poison at the start of its turn, and a lost turn's pause
        // (its spell's name on the panel) before the next stack.
        // C14a: Auto Combat (the panel's toggle, FUN_0062E9E0; the side's +0x4C / +0x474 flag): the computer's rule plays the player's side too until it is switched off.
        bool autoCombat = false;
        // A cheat, not in heroes4.exe: F freezes the computer's side - while it is on, every computer stack passes its turn.
        bool enemyFrozen = false;
        // S1: the spell being cast (-1: none) and whether the hero cast this turn.
        int32_t castingSpell = -1;
        // L3: `castingSpell` comes from a potion of the caster's backpack (a book entry with potions): drinking it costs no points.
        bool castingPotion = false;
        // I6: or from the caster's wand or casting staff (its index in the stack's charges; -1 none).
        int32_t castingCharges = -1;
        bool castThisTurn = false;
        // S4 (COMBAT.md 28d): the army spells. mass_spell.cpp's t_mass_spell_factory (FUN_0078C7F0 from the pairs at 0x0098BF08) makes each mass
        // spell out of its single one - the single's effect, power and target rules on every stack it may go on: Bloodfrenzy -> Bloodlust, Celestial
        // Armor -> Spiritual Armor, Holy Shout -> Holy Word, Mass Bless -> Bless ... (-1: not one of them).
        const auto massSingle = []( const int32_t spell ) {
            static constexpr std::array<std::pair<int32_t, int32_t>, 26> pairs{ { { 12, 13 },  { 29, 58 },   { 32, 61 },   { 52, 47 },   { 80, 10 },   { 127, 109 }, { 81, 15 },
                                                                                  { 82, 23 },  { 83, 27 },   { 84, 35 },   { 85, 45 },   { 86, 48 },   { 87, 104 },  { 88, 56 },
                                                                                  { 89, 102 }, { 90, 115 },  { 91, 117 },  { 92, 118 },  { 93, 120 },  { 94, 121 },  { 95, 140 },
                                                                                  { 96, 105 }, { 97, 143 },  { 98, 145 },  { 99, 148 },  { 100, 185 } } };
            for ( const auto & [mass, single] : pairs )
                if ( mass == spell )
                    return single;
            return -1;
        };
        // The army spells cast at once, without a target (t_mass_spell's +0xC, FUN_0078CB00): the mass spells and mass_spell.cpp's own Defender (31),
        // Unholy Song (34), Prayer (114) and Plague (110), which go on every stack their own columns allow. 🟡 Not yet: Mass Dispel, Mass Exorcism,
        // Mass Healing (their single spells are S5), Divine Intervention, Sanctuary, Mana Flare, Necromancy Ward, Life Drain.
        const auto armySpell = [&massSingle]( const int32_t spell ) {
            // S5: Mass Dispel / Mass Exorcism / Mass Healing now that their singles act; Divine Intervention (t_divine_intervention, 30) and Steal All
            // Enchantments (t_steal_all, 149) go on every stack they may at once too.
            if ( spell == 30 || spell == 149 )
                return true;
            return massSingle( spell ) >= 0 || spell == 31 || spell == 34 || spell == 114 || spell == CombatEffects::PLAGUE || spell == 4 // S4b
                   || spell == CombatEffects::MANA_FLARE || spell == CombatEffects::NECROMANCY_WARD || spell == CombatEffects::SANCTUARY || spell == CombatEffects::LIFE_DRAIN; // S4c
            // S4b: Armageddon (t_armageddon +0xC FUN_00718A20: at once, on everyone it may go on)
        };
        // S4c (COMBAT.md 28f), FUN_005EBE10: a spell's cost in battle - the caster's own (I5: a hero's through its worn artifacts, FUN_00725300), the table's
        // cost again under Power Drain (0x71) and again under Magic Leech (0x49), 2 less under Mana Flare (0x4D), at least 1.
        const auto combatCost = []( const CombatArmies::Figure & caster, const int32_t spell ) {
            const int32_t table = Game::Spells::info( spell ).cost;
            // A creature caster's: the percent its side's heroes' artifacts give (the Magic Amplifier -33, FUN_005D0500).
            int32_t cost = caster.stack.hero ? Game::ArtifactEffects::spellCost( caster.stack.equipped, spell, table )
                                             : table * ( 100 + caster.stack.spellCostPercent ) / 100;
            if ( caster.hasEffect( CombatEffects::POWER_DRAIN ) )
                cost += table;
            if ( caster.hasEffect( CombatEffects::MAGIC_LEECH ) )
                cost += table;
            if ( caster.hasEffect( CombatEffects::MANA_FLARE ) )
                cost -= 2;
            return std::max( 1, cost );
        };
        // I6, FUN_00612290: a cast from a wand or casting staff (the book's item entry, `castingCharges`) takes the spell's table cost
        // from its points (not under 0); every other cast the caster's spell points.
        const auto payForSpell = [&castingCharges, &combatCost]( CombatArmies::Figure & caster, const int32_t spell ) {
            if ( castingCharges >= 0 && static_cast<size_t>( castingCharges ) < caster.stack.charges.size()
                 && caster.stack.charges[static_cast<size_t>( castingCharges )].spell == spell ) {
                Game::CombatArmy::Stack::Charges & wand = caster.stack.charges[static_cast<size_t>( castingCharges )];
                wand.points = std::max( 0, wand.points - Game::Spells::info( spell ).cost );
                std::cout << "  from " << wand.artifact << ": " << wand.points << " / " << wand.maximum << " points left" << std::endl;
            }
            else {
                const int32_t cost = combatCost( caster, spell );
                if ( !caster.stack.hero ) // S7: a creature stack's own spell points (+0x38)
                    caster.spellPoints = std::max( 0, caster.spellPoints - cost );
                else
                    caster.stack.spellPoints = std::max( 0, caster.stack.spellPoints - cost );
                // S5 (COMBAT.md 28k), FUN_00612290 -> FUN_00612600: a caster under Spell Shackle (0x93) takes FUN_0040D000(the points spent, 0x93) - its
                // resistance off - with the spell's art (🟡 straight off its hit points here, without the exchange's number).
                if ( caster.hasEffect( 0x93 ) && CombatTurns::alive( caster ) ) {
                    const int32_t damage = CombatEffects::spellDamage( caster, nullptr, cost, 0x93 );
                    CombatMelee::Numbers numbers;
                    const int32_t hp = CombatMelee::numbers( caster, numbers ) ? std::max( numbers.hitPoints, 1 ) : 1;
                    const int32_t left = std::max( 0, CombatMelee::totalHitPoints( caster ) - damage );
                    caster.stack.count = ( left + hp - 1 ) / hp;
                    caster.wounds = caster.stack.count * hp - left;
                    std::cout << "  Spell Shackle: the caster takes " << damage << " (" << caster.stack.count << " left)" << std::endl;
                }
            }
            castingCharges = -1;
        };
        // S4c: the round until which a side may not cast Sanctuary again (battlefield +0x498 + side x 4: the round it was cast + 9, FUN_0057BF40).
        std::array<int32_t, 2> sanctuaryUntil{ -1, -1 };
        // What S1 casts: the single-target blessings and curses (damage, summoning and area spells wait for S2-S5).
        const auto castableSpell = [&armySpell]( const int32_t spell ) {
            const Game::Spells::Info & info = Game::Spells::info( spell );
            if ( armySpell( spell ) )
                return info.level > 0 && info.combat;
            // S5a: the summons (t_summoning_spell), cast at once.
            if ( ( spell >= 155 && spell <= 177 && spell != 158 && spell != 174 ) || spell == 187 )
                return info.level > 0 && info.combat;
            // S4b: the area spells - Fireball, Inferno, Cloud of Confusion, Fire Ring - and Chain Lightning.
            if ( spell == 43 || spell == 66 || spell == 19 || spell == 41 || spell == 17 || spell == 14 ) // S4d: Sparks
                return info.level > 0 && info.combat;
            // S3: the single-target damage spells - Magic Fist 72, Magic Arrow 71, Ice Bolt 63, Fire Bolt 39, Lightning 69, Holy Word 61 (Death targets only), Disintegrate 26,
            // Implosion 65 - and S1's single-target blessings and curses.
            static constexpr std::array<int32_t, 8> bolts{ 72, 71, 63, 39, 69, 61, 26, 65 };
            if ( std::find( bolts.begin(), bolts.end(), spell ) != bolts.end() )
                return info.level > 0 && info.combat;
            // S5 (COMBAT.md 28i): Animate Dead, Death Call, the Raise spells, Poison, Phantom Image and Create Illusion - aimed at one stack.
            static constexpr std::array<int32_t, 10> aimedSpecials{ 2, 0x18, 0x7C, 0x7D, 0x7E, 0x6F, 0x12, 0x40, 0x7B, 0x8E }; // S4e: Quicksand, Smoke
            if ( std::find( aimedSpecials.begin(), aimedSpecials.end(), spell ) != aimedSpecials.end() )
                return info.level > 0 && info.combat;
            return info.level > 0 && info.combat && ( info.blessing || info.curse ) && !info.damage && !info.summoning;
        };
        // S2 (COMBAT.md 28c): heroes4.exe's per-target check FUN_005B7660(caster, spell, target, text) and the help text it leaves: first the creature's
        // side (FUN_005B3330: immune_to_magic / fire / cold, not_mechanical / undead / elemental, no_effect - the order of CombatEffects::canAffect), then a
        // spell without the Enemies column refused on an enemy ("blessing.spells") and one without the Friends column refused on a friend ("curse.spells");
        // `aimed` (one stack, not an army spell) adds the Curse / Damage / Summoning and Blessing flag rules; Holy Word / Holy Shout only on Death targets.
        // A valid target: "cast_on.spells" - "Cast %spell_name on %the_creatures." 🟡 Not in: the protected enemy test (FUN_005F5740), the line of sight
        // of flag 0x80000 ("cannot_see.spells").
        const auto spellTargetCheck = [&]( const int32_t spell, const size_t index, const bool aimed = true ) -> std::pair<bool, std::string> {
            if ( acting < 0 || index >= scene.armies.figures.size() )
                return { false, {} };
            const CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
            const CombatArmies::Figure & target = scene.armies.figures[index];
            // S5 (COMBAT.md 28i): the raising spells, Resurrection and Acid also go on a stack whose creatures all died (its dead not lost for good).
            const int32_t deadPool = std::max( 0, target.startCount - target.lostForGood - target.stack.count );
            const bool raising = spell == 2 || spell == 0x18 || ( spell >= 0x7C && spell <= 0x7E );
            if ( !CombatTurns::alive( target ) && !( ( raising || spell == 0x85 || spell == 0 ) && !target.stack.hero && target.stack.count == 0 && deadPool > 0 )
                 && !( spell == 30 && target.stack.hero && !target.stack.empty() ) ) // Divine Intervention raises a fallen hero
                return { false, {} };
            const Game::Spells::Info & info = Game::Spells::info( spell );
            const bool friendly = target.side == caster.side;
            const bool one = target.stack.hero || target.stack.count == 1;
            const Game::Town::CreatureInfo * creature = target.stack.hero ? nullptr : Game::Town::creatureInfoById( target.stack.creature );
            const std::string name = target.stack.hero ? target.stack.heroName : creature == nullptr ? std::string() : one ? creature->name : creature->plural;
            const std::string theName = target.stack.hero ? name : "the " + name;
            const std::string spellName = info.name;
            const auto text = [&]( const std::string & key ) {
                std::string line = Game::Town::stringsText( key );
                const std::string capitalSpell = spellName;
                std::string capitalThe = theName;
                if ( !capitalThe.empty() )
                    capitalThe[0] = static_cast<char>( std::toupper( static_cast<unsigned char>( capitalThe[0] ) ) );
                for ( const auto & [token, value] : std::vector<std::pair<std::string, std::string>>{ { "%The_creatures", capitalThe },
                                                                                                    { "%The_creature", capitalThe },
                                                                                                    { "%the_creatures", theName },
                                                                                                    { "%the_creature", theName },
                                                                                                    { "%Spell_name", capitalSpell },
                                                                                                    { "%spell_name", spellName } } )
                    for ( size_t at = line.find( token ); at != std::string::npos; at = line.find( token, at + value.size() ) )
                        line.replace( at, token.size(), value );
                return line;
            };
            const std::string isAre = one ? ".is.spells" : ".are.spells";
            // S5, FUN_005B4A00's per-spell rules (🟡 their own refusal texts - DAT_00AA5xxx - not identified; "no_effect.spells" here).
            {
                const auto any = [&target]( const auto & test ) {
                    return std::any_of( target.effects.begin(), target.effects.end(), [&]( const CombatArmies::Figure::SpellEffect & e ) {
                        return !Game::Spells::info( e.spell ).cannotBeDispelled && test( Game::Spells::info( e.spell ) );
                    } );
                };
                CombatMelee::Numbers numbers;
                const int32_t hp = !target.stack.hero && CombatMelee::numbers( target, numbers ) ? std::max( numbers.hitPoints, 1 ) : 1;
                bool refused = false;
                if ( raising ) // 2, 0x18, 0x7C-0x7E: no hero, no Necromancy Ward, some dead to raise
                    refused = target.stack.hero || target.hasEffect( CombatEffects::NECROMANCY_WARD ) || deadPool == 0;
                else if ( spell == 0x85 ) // Resurrection: wounds or dead
                    refused = target.wounds == 0 && deadPool == 0;
                else if ( spell == 5 ) // Banish: a summoned stack (no army slot) and power for one creature at least
                    refused = target.slot >= 0 || CombatEffects::spellDamage( target, &caster, Game::Spells::power( 5, std::max( caster.stack.level, 1 ), 100 ), 5 ) < hp;
                else if ( spell == 7 ) // Bind Flyer: a flier
                    refused = !target.stack.flying;
                else if ( spell == 8 ) // Bind Wound: wounds
                    refused = target.wounds == 0;
                else if ( spell == 0x38 || spell == 0x58 || spell == 0x8B ) // Heal: wounds, Poison, Stun or Plague
                    refused = target.wounds == 0 && !target.hasEffect( CombatEffects::POISON ) && !target.hasEffect( CombatEffects::STUN ) && !target.hasEffect( CombatEffects::PLAGUE );
                else if ( spell == 0x1B || spell == 0x53 ) // Dispel: something to dispel
                    refused = !any( []( const Game::Spells::Info & ) { return true; } );
                else if ( spell == 0x23 || spell == 0x54 ) // Exorcism: a curse to lift
                    refused = !any( []( const Game::Spells::Info & i ) { return i.curse; } );
                else if ( spell == 0x2F || spell == 0x34 || spell == 0x5A || spell == 0x73 ) // Forgetfulness, Precision: a shooter
                    refused = !target.stack.ranged;
                else if ( spell == 0x71 || spell == 0x93 ) // Power Drain, Spell Shackle: a caster
                    refused = ( target.stack.hero ? target.stack.maxSpellPoints : target.spellPoints ) <= 0;
                else if ( spell == 0xB6 ) // Vampiric Touch: not a vampire already
                    refused = CombatMelee::hasAbility( target, "vampire" );
                else if ( spell == 136 ) // Sacrifice: a creature stack
                    refused = target.stack.hero;
                else if ( spell == 0x10 ) // Heavenly Shield: only the caster (t_self_target_spell)
                    refused = static_cast<int32_t>( index ) != acting;
                else if ( spell == 0x1C ) // Displacement: not a bound stack (FUN_005B4A00 case 0x1C: Binding 9)
                    refused = target.hasEffect( CombatEffects::BIND );
                if ( refused )
                    return { false, text( "no_effect.spells" ) };
            }
            if ( !CombatEffects::canAffect( target, spell ) ) {
                if ( CombatMelee::hasAbility( target, "magic_immunity" ) )
                    return { false, text( "immune_to_magic" + isAre ) };
                if ( info.fire && CombatMelee::hasAbility( target, "fire_resistance" ) )
                    return { false, text( "immune_to_fire" + isAre ) };
                if ( info.cold && CombatMelee::hasAbility( target, "cold_resistance" ) )
                    return { false, text( "immune_to_cold" + isAre ) };
                if ( !info.affectsMechanical && CombatMelee::hasAbility( target, "mechanical" ) )
                    return { false, text( "not_mechanical.spells" ) };
                if ( !info.affectsUndead && CombatMelee::hasAbility( target, "undead" ) )
                    return { false, text( "not_undead.spells" ) };
                if ( !info.affectsElementals && CombatMelee::hasAbility( target, "elemental" ) )
                    return { false, text( "not_elemental.spells" ) };
                if ( info.fear )
                    return { false, text( "immune_to_spell" + isAre ) };
                if ( spell == CombatEffects::HOLY_WORD || spell == CombatEffects::HOLY_SHOUT )
                    return { false, text( "evil_only.spells" ) };
                return { false, text( "no_effect.spells" ) };
            }
            // S4 (COMBAT.md 28d): FUN_005B3330 with a caster (FUN_005B3F80) tests the table's Enemies (flag 4) and Friends (flag 8) columns - all an army
            // spell's targets get; aimed at one stack, FUN_005B7660 then refuses a spell with none of Curse, Damage, Summoning on an enemy and one with
            // neither Blessing nor Summoning on a friend (the damage spells' columns allow friends).
            if ( !friendly && !info.enemies )
                return { false, text( "blessing.spells" ) };
            if ( friendly && !info.friends )
                return { false, text( "curse.spells" ) };
            if ( aimed && !friendly && !info.curse && !info.damage && !info.summoning )
                return { false, text( "blessing.spells" ) };
            if ( aimed && friendly && !info.blessing && !info.summoning )
                return { false, text( "curse.spells" ) };
            // C16c: 5. a spell with Line of Sight (flag 0x80000) the caster cannot see the target for (FUN_005707F0, COMBAT.md 30i) -
            // "cannot_see.spells": the castle walls block the line, or another stack that is not passed (an enemy; friends are) stands first.
            if ( aimed && info.lineOfSight && static_cast<int32_t>( index ) != acting ) {
                int32_t first = -1;
                const int32_t walls = CombatMelee::wallState( scene.armies, static_cast<size_t>( acting ), target.positionX() + target.size * 8,
                                                              target.positionY() + target.size * 8, static_cast<int32_t>( index ), &first );
                if ( walls == 2 || first != static_cast<int32_t>( index ) )
                    return { false, text( "cannot_see.spells" ) };
            }
            return { true, text( "cast_on.spells" ) };
        };
        const auto spellTargetValid = [&]( const int32_t spell, const size_t index ) { return spellTargetCheck( spell, index ).first; };
        bool poisonTick = false;
        bool spellTick = false; // S3: the exchange is the hero's damage spell; the turn ends after it
        bool regenerationTick = false; // C10d: the exchange is the acting stack's regeneration
        uint32_t lostTurnUntil = 0;
        // C12a, FUN_0056F420: when a side has no living stack the battle ends after a pause (3 s at the combat speed).
        uint32_t endAt = 0;
        int32_t endWinner = -2;
        std::function<void( uint32_t, bool )> beginTurn;
        std::function<void( uint32_t )> startTurn;
        startTurn = [&]( const uint32_t now ) {
            for ( CombatArmies::Figure & figure : scene.armies.figures )
                figure.active = false;
            if ( endAt != 0 )
                return;
            {
                bool alive[2]{ false, false };
                for ( const CombatArmies::Figure & figure : scene.armies.figures )
                    if ( CombatTurns::alive( figure ) )
                        alive[figure.side] = true;
                if ( !alive[0] || !alive[1] ) {
                    endWinner = alive[0] ? 0 : alive[1] ? 1 : -1;
                    endAt = std::max<uint32_t>( now + CombatTurns::scaled( 3000 ), 1 );
                    acting = -1;
                    scene.reach = CombatTurns::Reach{};
                    std::cout << "The battle is over: " << ( endWinner < 0 ? "everyone died" : endWinner == 0 ? "the attacker won" : "the defender won" ) << std::endl;
                    return;
                }
            }
            scene.reach = CombatTurns::Reach{};
            attackPlacesFor = -1;
            castThisTurn = false;
            castingSpell = -1;
            for ( ;; ) {
                acting = CombatTurns::nextFigure( scene.armies, lastSide );
                if ( acting < 0 ) {
                    CombatTurns::newRound( scene.armies, scene.blows );
                    // I6, FUN_005ED400: each worn wand or casting staff regains its points a round, up to its maximum.
                    for ( CombatArmies::Figure & figure : scene.armies.figures )
                        for ( Game::CombatArmy::Stack::Charges & wand : figure.stack.charges )
                            wand.points = std::min( wand.maximum, wand.points + wand.regain );
                    ++round;
                    acting = CombatTurns::nextFigure( scene.armies, lastSide );
                }
                if ( acting < 0 )
                    return;
                // FUN_005F3710: the stack's morale is checked once a round as it comes to act.
                CombatArmies::Figure & candidate = scene.armies.figures[static_cast<size_t>( acting )];
                const int32_t result = CombatTurns::checkMorale( candidate );
                if ( result == 2 ) {
                    std::cout << "Round " << round << ": " << ( candidate.side == 0 ? "attacker" : "defender" ) << " slot " << candidate.slot
                              << ": good morale (roll " << candidate.moraleRoll << ")" << std::endl;
                    moraleEvents.emplace_back( acting, "combat_action.good_morale" );
                }
                if ( result != 1 )
                    break;
                // Bad morale: "Bad Morale", the fidget, and the stack acts later this round (its key without the 1000).
                std::cout << "Round " << round << ": " << ( candidate.side == 0 ? "attacker" : "defender" ) << " slot " << candidate.slot
                          << ": bad morale (roll " << candidate.moraleRoll << "), it waits" << std::endl;
                moraleEvents.emplace_back( acting, "combat_action.bad_morale" );
                if ( !instantMorale ) {
                    candidate.action = "fidget";
                    candidate.frame = -1;
                    frozenFigure = acting;
                    moralePauseUntil = std::max<uint32_t>( now + CombatTurns::scaled( 1000 ), 1 );
                    return;
                }
            }
            CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
            figure.active = true;
            lastSide = figure.side;
            CombatTurns::activate( scene.armies, static_cast<size_t>( acting ) );
            std::cout << "Round " << round << ": " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << " acts (speed "
                      << figure.stack.speed << ", movement " << figure.stack.movement << ( figure.stack.flying ? ", flies" : "" ) << ")" << std::endl;
            beginTurn( now, true );
        };
        // FUN_00567EF0 after the activation: the poison (once a round), then a lost turn (Blind, Stun, Terror, Confusion, Wasp
        // Swarm with their name; Frozen silently) - marked as acted, its effects counted down - else the stack's turn.
        beginTurn = [&]( const uint32_t now, const bool poisonFirst ) {
            if ( acting < 0 )
                return;
            CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
            // C10d, FUN_005679F0 first: regeneration, once a round (+0xA4D, cleared by FUN_005ED400), heals up to 50 of the top
            // creature's wounds (🟡 a hero's 20 + 2 x level, C11; the Regeneration spell's power, C15) - its message, its number.
            // S5: the Regeneration spell (0x83) heals its power a turn the same way (🟡 its own step not traced; the ability's 50 when it has both).
            int32_t regenerationSpell = 0;
            for ( const CombatArmies::Figure::SpellEffect & effect : figure.effects )
                if ( effect.spell == CombatEffects::REGENERATION )
                    regenerationSpell = std::max( 1, effect.power );
            const bool regenerates = CombatMelee::hasAbility( figure, "regeneration" ) || regenerationSpell > 0;
            if ( poisonFirst && !figure.regenerated && figure.wounds > 0 && regenerates ) {
                figure.regenerated = true;
                const int32_t heal = CombatMelee::hasAbility( figure, "regeneration" ) ? 50 : regenerationSpell;
                exchange = CombatMelee::Exchange::regenerate( scene.armies, static_cast<size_t>( acting ), std::min( heal, figure.wounds ), scene.blows, now );
                regenerationTick = true;
                numbersShown = 0;
                spellAnimsShown = 0;
                for ( const std::string & line : exchange.log() )
                    std::cout << "  " << line << std::endl;
                exchangeLogged = exchange.log().size();
                return;
            }
            if ( poisonFirst && figure.hasEffect( CombatEffects::POISON ) && !figure.poisonedThisRound && figure.poison > 0 ) {
                figure.poisonedThisRound = true;
                exchange = CombatMelee::Exchange( scene.armies, static_cast<size_t>( acting ), CombatEffects::POISON, figure.poison, scene.blows, now );
                poisonTick = true;
                numbersShown = 0;
                spellAnimsShown = 0;
                for ( const std::string & line : exchange.log() )
                    std::cout << "  " << line << std::endl;
                exchangeLogged = exchange.log().size();
                return;
            }
            // S4, FUN_00567EF0: else Plague (+0x600, the damage its effect was put on with) the same way.
            int32_t plague = 0;
            for ( const CombatArmies::Figure::SpellEffect & effect : figure.effects )
                if ( effect.spell == CombatEffects::PLAGUE )
                    plague = effect.power;
            if ( poisonFirst && plague > 0 && !figure.poisonedThisRound ) {
                figure.poisonedThisRound = true;
                exchange = CombatMelee::Exchange( scene.armies, static_cast<size_t>( acting ), CombatEffects::PLAGUE, plague, scene.blows, now );
                poisonTick = true;
                numbersShown = 0;
                spellAnimsShown = 0;
                for ( const std::string & line : exchange.log() )
                    std::cout << "  " << line << std::endl;
                exchangeLogged = exchange.log().size();
                return;
            }
            if ( CombatEffects::skipsTurn( figure ) ) {
                const int32_t lost = CombatEffects::lostTurn( figure );
                std::cout << "  it loses its turn (" << ( lost >= 0 ? Game::Spells::info( lost ).name : std::string( "Frozen" ) ) << ")" << std::endl;
                if ( lost >= 0 )
                    moraleEvents.emplace_back( acting, "=" + Game::Spells::info( lost ).name );
                figure.acted = true;
                figure.active = false;
                CombatEffects::countDown( figure );
                scene.reach = CombatTurns::Reach{};
                if ( instantMorale )
                    startTurn( now );
                else
                    lostTurnUntil = std::max<uint32_t>( now + CombatTurns::scaled( lost >= 0 ? 1000 : 300 ), 1 );
                return;
            }
            if ( scene.armies.sides[static_cast<size_t>( figure.side )].computer || ( autoCombat && figure.side == 0 ) ) {
                computerUntil = now + CombatTurns::scaled( enemyFrozen && scene.armies.sides[static_cast<size_t>( figure.side )].computer ? 150 : 700 );
                return;
            }
            scene.reach = CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList );
        };
        // S4c: Sanctuary was cast this turn (its caster keeps it).
        bool sanctuaryJustCast = false;
        // S6 (COMBAT.md 28h), FUN_00574C60 -> FUN_00574640: the caster faces its target (FUN_005748C0: one of the four diagonals) and plays its
        // cast_spell animation with its sound (FUN_007DCC40(caster, facing, action 1, sound)); the spell goes off at the key frame (FUN_00568C40)
        // and the caster's action ends with the animation (FUN_00568BC0 -> FUN_005691E0) - an end of the turn asked for meanwhile waits for it.
        struct CastPlay
        {
            int32_t figure{ -1 };
            uint32_t start{ 0 };
            uint32_t key{ 0 };
            uint32_t end{ 0 };
            int32_t frameMs{ 100 };
            std::function<void( uint32_t )> apply;
            bool endTurnWaiting{ false };
        };
        CastPlay castPlay;
        const auto endTurn = [&]( const uint32_t now ) {
            if ( castPlay.figure >= 0 ) {
                castPlay.endTurnWaiting = true;
                return;
            }
            if ( acting >= 0 ) {
                CombatArmies::Figure & ended = scene.armies.figures[static_cast<size_t>( acting )];
                // S4c, FUN_005691E0: a stack under Sanctuary that took any action but Defend loses it.
                if ( ended.hasEffect( CombatEffects::SANCTUARY ) && !ended.defending && !sanctuaryJustCast ) {
                    CombatEffects::remove( ended, CombatEffects::SANCTUARY );
                    std::cout << "  it acted: Sanctuary is gone" << std::endl;
                }
                sanctuaryJustCast = false;
                scene.armies.figures[static_cast<size_t>( acting )].acted = true;
                // FUN_0056B310 -> FUN_005F2730: its timed effects lose a turn.
                CombatEffects::countDown( scene.armies.figures[static_cast<size_t>( acting )] );
            }
            startTurn( now );
        };
        startTurn( 0 );

        const auto renderStart = std::chrono::steady_clock::now();
        engine4heroes::Image ground = scene.render( 0 );
        std::cout << "Battlefield drawn in "
                  << std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - renderStart ).count() << " ms" << std::endl;
        std::vector<int32_t> shownFrames = scene.frames( 0 );
        // C8d, FUN_005655E0: the mode the acting stack's button shows - its chosen one (+0xB6C), but spell without spell points
        // (🟡 none until C15) and ranged when it cannot shoot (no shots, an enemy engaging it) fall back: spell to ranged, ranged
        // to melee.
        const auto shownMode = [&]() -> int32_t {
            if ( acting < 0 )
                return 2;
            int32_t mode = scene.armies.figures[static_cast<size_t>( acting )].mode;
            if ( mode == 3 )
                mode = 0;
            if ( mode == 0 && !CombatMelee::canShoot( scene.armies, static_cast<size_t>( acting ) ) )
                mode = 2;
            return mode;
        };
        // C7: the acting stack shoots when its mode is ranged.
        const auto shootMode = [&]() { return acting >= 0 && !walk.active() && !exchange.active() && shownMode() == 0; };
        // C8d: the floating numbers in flight (FUN_005661F0), each 300000 / combat speed % ms.
        std::vector<FloatingNumber> floats;
        // The screen point over a stack's head: its footprint's centre raised by its height (FUN_005F6FE0, like the labels).
        const auto headPoint = [&]( const CombatArmies::Figure & figure ) -> engine4heroes::Point {
            const int32_t cx = figure.positionX() + figure.size * 8, cy = figure.positionY() + figure.size * 8;
            const int32_t z = CombatObstacles::heightAt( scene.field, cx, cy ) + figure.height + figure.raise;
            const int32_t fieldX = cy - cx + Battlefield::fieldWidth / 2;
            const int32_t fieldY = ( cx + cy ) / 2 - ( CombatObstacles::gridRowCount * 16 - Battlefield::fieldHeight ) / 2 - z + scene.field.viewRaise;
            const double scaleX = static_cast<double>( ground.width() ) / Battlefield::fieldWidth;
            const double scaleY = static_cast<double>( ground.height() ) / Battlefield::fieldHeight;
            return { layout.battlefield.x + static_cast<int32_t>( std::lround( fieldX * scaleX ) ), layout.battlefield.y + static_cast<int32_t>( std::lround( fieldY * scaleY ) ) };
        };
        // FUN_00575960: an effect's animation starts over its stack (nothing when the spell has no art).
        const auto playSpell = [&]( const int32_t figure, const int32_t spell, const uint32_t now ) {
            if ( figure < 0 )
                return;
            if ( const SpellArt * art = spellArtOf( spell ) ) {
                playingSpells.push_back( { figure, art, now } );
                CombatSounds::spell( spell ); // S6: FUN_005754B0 plays the spell's sound with its art (FUN_00611400) - only when it has art
            }
        };
        // S6 (FUN_00574C60): the acting caster turns to the point (1/16 cell; -1: it keeps its facing), plays cast_spell with its sound, and `apply`
        // runs at the animation's key frame - at once without art, in a quick battle and headless (H4_COMBAT_CASTANIM=1 plays it there too).
        bool simulating = false; // S8: the computer's instant turns (simulate) - casts go off at once
        const bool instantCasts = quick || ( std::getenv( "H4_COMBAT_SHOT" ) != nullptr && std::getenv( "H4_COMBAT_CASTANIM" ) == nullptr );
        const auto beginCast = [&]( const int32_t towardX16, const int32_t towardY16, std::function<void( uint32_t )> apply, const uint32_t now ) {
            if ( acting < 0 ) {
                apply( now );
                return;
            }
            CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
            const int32_t cx = caster.positionX() + caster.size * 8, cy = caster.positionY() + caster.size * 8;
            if ( towardX16 >= 0 && ( towardX16 != cx || towardY16 != cy ) ) {
                // FUN_005748C0: ((the angle + 45) / 90 & 3) x 2 - the diagonal nearest the target.
                const int32_t angle = CombatMelee::angleOf( towardX16 - cx, towardY16 - cy );
                caster.facing = CombatMelee::facingOf( ( ( angle + 45 ) / 90 % 4 ) * 90 );
            }
            const AdvActor::Model * actor = caster.stack.figure.empty() ? nullptr : AdvActor::combatModel( caster.stack.figure );
            const AdvActor::ActionGroup * group = actor != nullptr ? actor->group( "cast_spell" ) : nullptr;
            const AdvObject::Model * model = nullptr;
            for ( const int32_t turn : { 0, 1, -1, 2, -2, 3, -3, 4 } )
                if ( group != nullptr && model == nullptr )
                    model = AdvActor::combatObjectModel( caster.stack.figure, "cast_spell", ( caster.facing + turn + AdvActor::FacingCount ) % AdvActor::FacingCount );
            if ( instantCasts || simulating || model == nullptr || model->frameCount() <= 0 ) {
                CombatSounds::action( caster, "cast_spell" );
                apply( now );
                return;
            }
            const int32_t frames = model->frameCount();
            castPlay = CastPlay{};
            castPlay.figure = acting;
            castPlay.start = now;
            castPlay.frameMs = CombatTurns::frameMs( group->fps );
            castPlay.key = now + static_cast<uint32_t>( std::clamp( group->keyFrame, 0, frames - 1 ) * castPlay.frameMs );
            castPlay.end = now + static_cast<uint32_t>( frames * castPlay.frameMs );
            castPlay.apply = std::move( apply );
            caster.action = "cast_spell";
            caster.frame = 0;
            scene.reach = CombatTurns::Reach{}; // nothing else may be done meanwhile
            castThisTurn = true;
            CombatSounds::action( caster, "cast_spell" );
            std::cout << "  casts: " << frames << " frames of " << castPlay.frameMs << " ms, the spell at frame " << ( castPlay.key - now ) / castPlay.frameMs << std::endl;
        };
        // S6: the cast animation at `now` - the spell applied at the key frame, the caster's frame, its end (and the turn's, when it waits for it).
        // False when no cast plays.
        const auto advanceCast = [&]( const uint32_t now ) {
            if ( castPlay.figure < 0 )
                return false;
            if ( castPlay.apply && now >= castPlay.key ) {
                const std::function<void( uint32_t )> apply = std::move( castPlay.apply );
                castPlay.apply = nullptr;
                apply( now );
            }
            CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( castPlay.figure )];
            if ( now < castPlay.end ) {
                caster.action = "cast_spell";
                caster.frame = static_cast<int32_t>( ( now - castPlay.start ) / static_cast<uint32_t>( std::max( castPlay.frameMs, 1 ) ) );
            }
            else {
                caster.action = "wait";
                caster.frame = -1;
                const bool endTurnWaiting = castPlay.endTurnWaiting;
                castPlay = CastPlay{};
                if ( endTurnWaiting )
                    endTurn( now );
            }
            return true;
        };
        const auto spawnSpellAnims = [&]( const CombatMelee::Exchange & ended, const uint32_t now ) {
            const std::vector<CombatMelee::Exchange::SpellAnim> & anims = ended.spellAnims();
            for ( ; spellAnimsShown < anims.size(); ++spellAnimsShown )
                playSpell( anims[spellAnimsShown].figure, anims[spellAnimsShown].spell, now );
        };
        // FUN_005EF290 -> FUN_005661F0: a stack that took damage gets "-damage" (Show Damage Numbers) and, when any died,
        // "-deaths" after it (Show Death Numbers), at its centre raised by its height, in its player's colour.
        // C10a: each phase of an exchange shows its numbers when its losses are counted; `numbersShown` of the exchange's
        // losses are up already.
        const auto spawnNumbers = [&]( const CombatMelee::Exchange & ended, const uint32_t now ) {
            spawnSpellAnims( ended, now );
            const std::vector<CombatMelee::Exchange::Loss> & losses = ended.losses();
            for ( size_t lossIndex = numbersShown; lossIndex < losses.size(); ++lossIndex ) {
                const CombatMelee::Exchange::Loss & loss = losses[lossIndex];
                const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( loss.figure )];
                const int32_t cx = figure.positionX() + figure.size * 8, cy = figure.positionY() + figure.size * 8;
                const int32_t z = CombatObstacles::heightAt( scene.field, cx, cy ) + figure.height + figure.raise;
                const int32_t fieldX = cy - cx + Battlefield::fieldWidth / 2;
                const int32_t fieldY = ( cx + cy ) / 2 - ( CombatObstacles::gridRowCount * 16 - Battlefield::fieldHeight ) / 2 - z + scene.field.viewRaise;
                const double scaleX = static_cast<double>( ground.width() ) / Battlefield::fieldWidth;
                const double scaleY = static_cast<double>( ground.height() ) / Battlefield::fieldHeight;
                FloatingNumber number;
                number.colour = playerNumberColour( scene.armies.sides[static_cast<size_t>( figure.side )].player );
                number.x = layout.battlefield.x + static_cast<int32_t>( std::lround( fieldX * scaleX ) );
                number.y = layout.battlefield.y + static_cast<int32_t>( std::lround( fieldY * scaleY ) );
                number.start = now;
                number.life = CombatTurns::scaled( 3000 );
                // C10f: a vampire's heal (FUN_005F38F0 -> FUN_00566B60) - "+hit points" (🟡 its icon not looked up).
                if ( loss.healed > 0 && combatOptions.otherNumbers ) {
                    number.text = "+" + std::to_string( loss.healed );
                    number.icon = "heal"; // FUN_005F38F0 pushes 2: combat_messages heal
                    floats.push_back( number );
                    std::cout << "  numbers over " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": +" << loss.healed << std::endl;
                    continue;
                }
                if ( combatOptions.damageNumbers && loss.damage > 0 ) {
                    number.text = "-" + std::to_string( loss.damage );
                    // FUN_005661F0: a lucky blow's number shows good_luck, an unlucky one's bad_luck (icons 6 / 7).
                    number.icon = loss.luck == 1 ? "good_luck" : loss.luck == 2 ? "bad_luck" : "damage";
                    floats.push_back( number );
                    // The deaths follow on the same line, after the damage text and its icon (FUN_005661F0 / FUN_005666B0).
                    static const std::vector<std::pair<std::string, engine4heroes::Sprite>> icons = loadNamedLayers( "layers.icons.combat_messages.h4d" );
                    int32_t iconWidth = 0;
                    for ( const auto & [name, icon] : icons )
                        if ( name == number.icon )
                            iconWidth = icon.x() + icon.width();
                    number.x += engine4heroes::Text{ number.text, { engine4heroes::fontForBoxHeight( layout.battlefield.width * 40 / Battlefield::fieldWidth ),
                                                                     engine4heroes::FontColor::WHITE } }.width() + 2 + iconWidth;
                }
                if ( combatOptions.deathNumbers && loss.deaths > 0 ) {
                    number.text = "-" + std::to_string( loss.deaths );
                    number.icon = loss.icon.empty() ? "death" : loss.icon; // stone gaze: stoned (FUN_00878D90)
                    floats.push_back( number );
                }
                std::cout << "  numbers over " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": -" << loss.damage << " damage, -"
                          << loss.deaths << " dead" << std::endl;
            }
        };
        // C8: the action message the creature panel shows (COMBAT.md 14b) - a blow's while its animation plays, Wait's and
        // Defend's for 1500 x 100 / combat speed % ms (FUN_006065B0).
        struct TimedMessage
        {
            int32_t figure{ -1 };
            std::string key;
            uint32_t until{ 0 };
        } timedMessage;
        const auto panelMessage = [&]( const uint32_t timeMs, int32_t & figure, std::string & key ) {
            if ( exchange.active() && exchange.message( timeMs, figure, key ) )
                return true;
            if ( timedMessage.figure >= 0 && timeMs < timedMessage.until ) {
                figure = timedMessage.figure;
                key = timedMessage.key;
                return true;
            }
            return false;
        };
        const auto postMessage = [&]( const int32_t figure, const std::string & key, const uint32_t now ) { timedMessage = { figure, key, now + CombatTurns::scaled( 1500 ) }; };
        // What the panel shows, to tell when it changes.
        const auto panelState = [&]( const uint32_t timeMs ) {
            int32_t figure = -1;
            std::string key;
            const bool message = panelMessage( timeMs, figure, key );
            std::string state = message ? key + "@" + std::to_string( figure ) : "active@" + std::to_string( acting );
            if ( !message && acting >= 0 ) {
                const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                state += "/" + std::to_string( self.wounds ) + "/" + std::to_string( self.shots ) + "/" + std::to_string( self.stack.count ) + "/m"
                         + std::to_string( shownMode() ) + ( self.waited ? "w" : "" );
            }
            // COMBAT.md 18l: the spell animations change frame.
            for ( const PlayingSpell & playing : playingSpells ) {
                const uint32_t frameMs = std::max<uint32_t>( 1, CombatTurns::scaled( static_cast<uint32_t>( playing.art->animation.frameMs ) ) );
                if ( timeMs >= playing.start && ( timeMs - playing.start ) / frameMs < playing.art->animation.frames.size() )
                    state += "~" + std::to_string( playing.figure ) + ":" + std::to_string( ( timeMs - playing.start ) / frameMs );
            }
            for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                const CombatArmies::Figure & stackAt = scene.armies.figures[i];
                if ( !CombatTurns::alive( stackAt ) )
                    continue;
                const SpellArt * art = stackAt.hasEffect( CombatEffects::HYPNOTIZE ) || stackAt.hasEffect( CombatEffects::CHARM ) ? spellArt( "hypnotize_effect" )
                                       : stackAt.hasEffect( 6 ) ? spellArt( "berserk_effect" )
                                                               : nullptr;
                if ( art != nullptr )
                    state += "^" + std::to_string( i ) + ":" + std::to_string( timeMs / static_cast<uint32_t>( art->animation.frameMs ) );
            }
            // C8d: the floating numbers move every 100 ms.
            for ( const FloatingNumber & number : floats )
                if ( timeMs >= number.start && timeMs - number.start < number.life )
                    state += "#" + std::to_string( ( timeMs - number.start ) / 100 );
            return state;
        };
        // The panel's texts (FUN_006307B0): font 14 (prose_antique.14), black, centred in their boxes (+0xC4 = 1).
        const auto writeInBox = [&]( const std::string & box, const std::string & text ) {
            const auto place = layout.places.find( box );
            if ( place == layout.places.end() || text.empty() )
                return;
            const engine4heroes::Rect & r = place->second;
            const engine4heroes::Text line{ text, { engine4heroes::FontSize::DIALOG_CAPTION, engine4heroes::FontColor::GRAY } };
            const int32_t height = line.height( r.width );
            // 🟡 Centred down the box too (the text window's vertical placement is not traced).
            line.draw( r.x, r.y + std::max( 0, ( r.height - height ) / 2 ), r.width, display );
        };
        // FUN_00631940 / FUN_00631A70: with a message, its figure's picture and the action's name, the stat icons and texts
        // hidden; otherwise the acting stack's picture, the icons, and its hit points left (the top creature's: hit points -
        // wounds, FUN_005F70D0), spell points and shots (" %i " + "Shots", "Inf" when unlimited, "N/A" for a non-shooter).
        const auto drawPanel = [&]( const uint32_t timeMs ) {
            int32_t messageFigure = -1;
            std::string messageKey;
            const bool message = panelMessage( timeMs, messageFigure, messageKey );
            const int32_t pictured = message ? messageFigure : acting;
            if ( pictured >= 0 && !layout.ring.empty() ) {
                const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( pictured )];
                // 🟡 Centred in the ring (FUN_0064DDB0 places it by a "hero_icon" marker of a layout not found); heroes get
                // their portraits with C11.
                // C11c: a hero's portrait (vtable +0x48 at 52 px, FUN_00729AA0).
                if ( const engine4heroes::Sprite * picture = figure.stack.hero ? ( figure.stack.portrait52 != nullptr && !figure.stack.portrait52->empty() ? figure.stack.portrait52.get() : nullptr )
                                                                              : creaturePicture( figure.stack.creature ) )
                    engine4heroes::Blit( *picture, display, layout.ring.x() + ( layout.ring.width() - picture->width() ) / 2,
                                         layout.ring.y() + ( layout.ring.height() - picture->height() ) / 2 );
            }
            if ( !layout.ring.empty() )
                engine4heroes::Blit( layout.ring, display, layout.ring.x(), layout.ring.y() );
            if ( message ) {
                // C10b: "=<text>" is a spell's name (the fire shield's, the lightning's), shown as it is.
                writeInBox( "action_text", actionText( messageKey ) );
                return;
            }
            for ( const auto & [name, icon] : layout.statIcons )
                engine4heroes::Blit( icon, display, icon.x(), icon.y() );
            if ( acting < 0 )
                return;
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            // C11a: a hero's hit points are its own (COMBAT.md 19); its spell points come with C15.
            CombatMelee::Numbers shownNumbers;
            CombatMelee::numbers( self, shownNumbers );
            writeInBox( "health_text", std::to_string( std::max( 0, shownNumbers.hitPoints - self.wounds ) ) );
            // The stack's vtable +0x60: a hero's spell points (C11c), a creature's from table.creatures (C10d).
            writeInBox( "spell_points_text", std::to_string( self.stack.hero ? self.stack.spellPoints : self.spellPoints ) );
            writeInBox( "shots_text", !self.stack.ranged ? Game::Town::stringsText( "not_applicable.dialog" )
                                      : CombatMelee::hasAbility( self, "unlimited_shots" ) ? Game::Town::stringsText( "infinity_abbreviation.misc" )
                                      : self.stack.ranged ? " " + std::to_string( self.shots ) + " " + Game::Town::stringsText( "shots.dialog" )
                                                         : Game::Town::stringsText( "not_applicable.dialog" ) );
        };
        // FUN_005655E0 -> FUN_00650ED0 (COMBAT.md 28j): Cast Spell is live for the stack whose turn the player plays when it has spell points (vtable +0x60;
        // a creature's from the table, with spells to cast), or is a hero with a spell item - charges on a staff or wand, a combat potion
        // (FUN_00547E20 / FUN_00547E80); else it is greyed out (its Disabled look, a click does nothing). While a spell is aimed it is live (Cancel Spell).
        const auto castButtonShown = [&]() {
            if ( castingSpell >= 0 )
                return true;
            if ( acting < 0 || autoCombat )
                return false;
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            if ( self.side != 0 || scene.armies.sides[0].computer )
                return false;
            if ( !self.stack.hero )
                return creatureMaxSpellPoints( self ) > 0 && std::any_of( creatureSpellIds( self.stack.creature ).begin(), creatureSpellIds( self.stack.creature ).end(),
                                                                          []( const int32_t spell ) { return spell != 0x81; } );
            if ( self.stack.spellPoints > 0 && !self.stack.spells.empty() )
                return true;
            if ( std::any_of( self.stack.charges.begin(), self.stack.charges.end(), []( const auto & wand ) { return wand.spell >= 0 && wand.points > 0; } ) )
                return true;
            return std::any_of( self.stack.potions.begin(), self.stack.potions.end(), []( const auto & potion ) { return Game::Spells::info( potion.second ).combat; } );
        };
        // The help balloon resting over a panel element (t_help_balloon, UI.md), drawn over the screen until the mouse moves.
        std::string balloonText;
        engine4heroes::Point balloonAt{ 0, 0 };
        const auto draw = [&]( const uint32_t timeMs ) {
            engine4heroes::Fill( display, 0, 0, display.width(), display.height(), 0xFF000000u );
            engine4heroes::Copy( ground, 0, 0, display, layout.battlefield.x, layout.battlefield.y, ground.width(), ground.height() );
            for ( const engine4heroes::Sprite & piece : layout.art )
                engine4heroes::Blit( piece, display, piece.x(), piece.y() );
            for ( const PanelButton & b : layout.buttons ) {
                const bool hovered = events.isMouseCursorPosInArea( b.area );
                const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( b.area ) || ( autoCombat && b.marker == "auto_attack" );
                const bool modeButton = b.marker == "melee" && !b.modeLooks[static_cast<size_t>( shownMode() )].empty();
                const auto & looks = modeButton ? b.modeLooks[static_cast<size_t>( shownMode() )] : b.looks;
                // FUN_005655E0: Wait is disabled once the stack waited (FUN_00633300).
                const bool disabled = ( b.marker == "wait" && acting >= 0 && scene.armies.figures[static_cast<size_t>( acting )].waited )
                                      || ( b.marker == "cast_spell" && !castButtonShown() ); // FUN_005655E0 -> FUN_00633270: Cast Spell greyed out
                // S1: while a spell is being cast the Cast Spell place shows Cancel Spell (layers.button.combat.cancel_spell).
                static const std::vector<std::pair<std::string, engine4heroes::Sprite>> cancelArt = loadNamedLayers( "layers.button.combat.cancel_spell.h4d" );
                std::map<std::string, engine4heroes::Sprite> cancelLooks;
                if ( castingSpell >= 0 && b.marker == "cast_spell" )
                    for ( const auto & [lookName, art] : cancelArt )
                        cancelLooks.emplace( lookName, art );
                const auto & shownLooks = cancelLooks.empty() ? looks : cancelLooks;
                auto look = shownLooks.find( disabled ? "disabled" : pressed ? "pressed" : hovered ? "highlighted" : "released" );
                if ( look == shownLooks.end() )
                    look = shownLooks.find( "released" );
                if ( look != looks.end() )
                    engine4heroes::Blit( look->second, display, b.area.x + look->second.x(), b.area.y + look->second.y() );
            }
            // COMBAT.md 18l: the spell animations over the stacks - the effects going on once, and Hypnotize / Charm / Berserk looped
            // while they hold (only when no other animation plays over the stack, FUN_005F7150's +0xBFC test).
            {
                const auto drawSpell = [&]( const SpellArt & art, const CombatArmies::Figure & figure, const uint32_t frameIndex ) {
                    const engine4heroes::Point head = headPoint( figure );
                    const int32_t index = art.animation.frames[frameIndex % art.animation.frames.size()];
                    if ( index < 0 || index >= static_cast<int32_t>( art.animation.images.size() ) )
                        return;
                    const engine4heroes::Sprite & image = art.animation.images[static_cast<size_t>( index )];
                    if ( image.empty() )
                        return;
                    // The canvas's bottom centre on the head.
                    const int32_t originX = head.x - ( art.right - art.left ) / 2 - art.left;
                    const int32_t originY = head.y - ( art.bottom - art.top ) - art.top;
                    engine4heroes::Blit( image, display, originX + image.x(), originY + image.y() );
                };
                std::vector<bool> busy( scene.armies.figures.size(), false );
                for ( const PlayingSpell & playing : playingSpells ) {
                    const uint32_t frameMs = std::max<uint32_t>( 1, CombatTurns::scaled( static_cast<uint32_t>( playing.art->animation.frameMs ) ) );
                    if ( timeMs < playing.start || ( timeMs - playing.start ) / frameMs >= playing.art->animation.frames.size() )
                        continue;
                    busy[static_cast<size_t>( playing.figure )] = true;
                    drawSpell( *playing.art, scene.armies.figures[static_cast<size_t>( playing.figure )], ( timeMs - playing.start ) / frameMs );
                }
                for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                    const CombatArmies::Figure & figure = scene.armies.figures[i];
                    if ( busy[i] || !CombatTurns::alive( figure ) )
                        continue;
                    const SpellArt * art = figure.hasEffect( CombatEffects::HYPNOTIZE ) || figure.hasEffect( CombatEffects::CHARM ) ? spellArt( "hypnotize_effect" )
                                           : figure.hasEffect( 6 ) ? spellArt( "berserk_effect" ) // Berserk
                                                                   : nullptr;
                    if ( art != nullptr )
                        drawSpell( *art, figure, timeMs / static_cast<uint32_t>( art->animation.frameMs ) );
                }
            }
            // The floating numbers over the field: 1 px up and left every 100 ms (FUN_0088C930( .., -1, -1, 100 )).
            {
                static const std::vector<std::pair<std::string, engine4heroes::Sprite>> messageIcons = loadNamedLayers( "layers.icons.combat_messages.h4d" );
                const int32_t fontHeight = layout.battlefield.width * 40 / Battlefield::fieldWidth;
                const engine4heroes::FontSize size = engine4heroes::fontForBoxHeight( fontHeight );
                for ( const FloatingNumber & number : floats ) {
                    if ( timeMs < number.start || timeMs - number.start >= number.life )
                        continue;
                    const int32_t step = static_cast<int32_t>( ( timeMs - number.start ) / 100 );
                    const engine4heroes::Image text = colouredText( number.text, size, number.colour );
                    const int32_t x = number.x - step, y = number.y - step;
                    engine4heroes::Blit( text, display, x, y );
                    for ( const auto & [name, icon] : messageIcons )
                        if ( name == number.icon && !icon.empty() ) {
                            engine4heroes::Blit( icon, display, x + text.width() + icon.x(), y + icon.y() );
                            break;
                        }
                }
            }
            drawPanel( timeMs );
            if ( !balloonText.empty() )
                Game::drawHelpBalloon( balloonText, balloonAt.x, balloonAt.y );
        };
        // The panel's help (FUN_0062EC60 / FUN_006307B0 give each button and stat its table.interface "combat_screen" row):
        // the element under the mouse, or an empty item.
        const auto panelHelpAt = [&]( const engine4heroes::Point & mouse, engine4heroes::Rect & area ) -> std::string {
            for ( const PanelButton & b : layout.buttons ) {
                if ( !( b.area & mouse ) )
                    continue;
                area = b.area;
                if ( b.marker == "melee" ) {
                    static constexpr std::array<const char *, 5> modeHelp{ "ranged_mode", "strike_and_return", "melee_mode", "spell_mode", "cursor_mode" };
                    return modeHelp[static_cast<size_t>( shownMode() )];
                }
                if ( b.marker == "auto_attack" )
                    return "auto_combat";
                if ( b.marker == "combat_options" )
                    return "options";
                return b.marker;
            }
            int32_t figure = -1;
            std::string key;
            if ( panelMessage( clock(), figure, key ) )
                return {};
            for ( const auto & [box, item] : { std::pair<const char *, const char *>{ "health_icon", "hits_left" },
                                               { "spell_points_icon", "spell_points_left" },
                                               { "shots_icon", "shots_left" },
                                               { "health_text", "hits_left" },
                                               { "spell_points_text", "spell_points_left" },
                                               { "shots_text", "shots_left" } } ) {
                const auto place = layout.places.find( box );
                if ( place == layout.places.end() || !( place->second & mouse ) )
                    continue;
                // The texts are shown (and so answer) only while a stack acts.
                if ( std::strstr( box, "_text" ) != nullptr && acting < 0 )
                    continue;
                area = place->second;
                return item;
            }
            return {};
        };

        // The stack's place under the mouse: the footprint centred on the cell there, as the formations
        // place it. (-1, -1) off the field.
        const auto hoveredPlace = [&]( const engine4heroes::Point & mouse ) -> CombatTurns::Cell {
            if ( acting < 0 || !( layout.battlefield & mouse ) )
                return { -1, -1 };
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            const CombatTurns::Cell cell = CombatTurns::cellAt( scene.field, static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ),
                                                                 static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY ) );
            if ( cell.first < 0 )
                return cell;
            const int32_t size = scene.armies.figures[static_cast<size_t>( acting )].size;
            return { cell.first - ( size - 1 ) / 2, cell.second - ( size - 1 ) / 2 };
        };
        // C6: the enemy stack whose footprint is under the mouse (🟡 heroes4.exe picks by the figure's image) and
        // the place to strike it from (FUN_0056F600), or -1 / null.
        const auto enemyAt = [&]( const engine4heroes::Point & mouse, CombatTurns::Cell & point ) -> int32_t {
            point = { -1, -1 };
            if ( acting < 0 || walk.active() || exchange.active() || scene.reach.figure < 0 || !( layout.battlefield & mouse ) )
                return -1;
            if ( shownMode() == 4 )
                return -1; // C8d: Move - a click goes where it points, never strikes
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            if ( !CombatMelee::fights( self ) )
                return -1;
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            point = CombatTurns::pointAt( scene.field, static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ),
                                          static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY ) );
            if ( point.first < 0 )
                return -1;
            const int32_t row = point.first / 16, col = point.second / 16;
            for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                const CombatArmies::Figure & other = scene.armies.figures[i];
                const int32_t r = row - other.row, c = col - other.col;
                if ( other.side == self.side || !CombatMelee::fights( other ) || r < 0 || c < 0 || r >= other.size || c >= other.size )
                    continue;
                // C10e, FUN_005F5740: a coward cannot attack a stack with at least its total hit points.
                if ( CombatEffects::attackBlocked( self, other ) ) // S4c: or under Sanctuary
                    continue;
                if ( CombatObstacles::footprint( other.size )[static_cast<size_t>( r * other.size + c )] )
                    return static_cast<int32_t>( i );
            }
            return -1;
        };
        // C8c: the living stack (either side, heroes too) whose footprint is under the mouse (FUN_0056C800; 🟡 heroes4.exe
        // picks by the figure's image), or -1.
        const auto stackAt = [&]( const engine4heroes::Point & mouse ) -> int32_t {
            if ( !( layout.battlefield & mouse ) )
                return -1;
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            const CombatTurns::Cell point = CombatTurns::pointAt( scene.field, static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ),
                                                                  static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY ) );
            if ( point.first < 0 )
                return -1;
            const int32_t row = point.first / 16, col = point.second / 16;
            for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                const CombatArmies::Figure & other = scene.armies.figures[i];
                const int32_t r = row - other.row, c = col - other.col;
                if ( other.stack.empty() || r < 0 || c < 0 || r >= other.size || c >= other.size )
                    continue;
                if ( CombatObstacles::footprint( other.size )[static_cast<size_t>( r * other.size + c )] )
                    return static_cast<int32_t>( i );
            }
            return -1;
        };
        // S4b (COMBAT.md 28e): the area spells' aim. fireball.cpp's t_fireball (Fireball 43, Cloud of Confusion 19: radius 0x40; t_inferno 66: 0x70;
        // vtable +0x48) aims at the cell under the mouse (FUN_00564E70, the point its centre); t_fire_ring (41) at the stack under the mouse - its
        // centre, the ring 8 x its size + 0x30 out, the stack itself spared (FUN_00715E30) - or else at the cell, 8 x 3 + 0x30 (FUN_00715EA0).
        // The stacks taken (FUN_00717030 / FUN_00715C50): every living one whose edge - |centre - point| - 8 x size (FUN_005F4540) - is under the
        // radius and that the spell may go on (FUN_005B63D0: immunities, the Friends / Enemies columns - friends too). The cast needs an enemy among
        // them (FUN_00717280 / FUN_005B7370: "no_enemies.spells", else "cast_spell.spells"). 🟡 The line of sight to the point (FUN_00570550:
        // "cannot_see_cell.spells") - only castle walls block it (C16); the cell centre taken as +8 (the original's offset 0x00ABA870 is set at start).
        struct SpellAim
        {
            bool valid{ false };
            int32_t x16{ 0 }, y16{ 0 };
            std::vector<size_t> targets;
            bool enemy{ false };
            bool unseen{ false }; // C16c: the caster cannot see the point ("cannot_see_cell.spells")
        };
        const auto blastRadius = []( const int32_t spell ) { return spell == 43 || spell == 19 ? 0x40 : spell == 66 ? 0x70 : 0; };
        const auto aimsAtPoint = [&blastRadius]( const int32_t spell ) { return blastRadius( spell ) > 0 || spell == 41; };
        // The aim at cell (row, col); `over`: the stack there (Fire Ring rings it), -1 none.
        const auto spellAimAt = [&]( const int32_t spell, const int32_t row, const int32_t col, const int32_t over ) {
            SpellAim aim;
            if ( acting < 0 || !aimsAtPoint( spell ) || row < 0 )
                return aim;
            int32_t radius = blastRadius( spell );
            int32_t spared = -1;
            aim.x16 = row * 16 + 8;
            aim.y16 = col * 16 + 8;
            if ( spell == 41 ) {
                if ( over >= 0 && CombatTurns::alive( scene.armies.figures[static_cast<size_t>( over )] ) ) {
                    const CombatArmies::Figure & ringed = scene.armies.figures[static_cast<size_t>( over )];
                    aim.x16 = ringed.row * 16 + ringed.size * 8;
                    aim.y16 = ringed.col * 16 + ringed.size * 8;
                    radius = 8 * ringed.size + 0x30;
                    spared = over;
                }
                else
                    radius = 8 * 3 + 0x30;
            }
            const CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
            // C16c (COMBAT.md 30i): FUN_00570FF0 / FUN_00570550 - the caster sees the point when the walls do not block the line and the point
            // does not lie beyond the first enemy on it ((point - its centre) . (its centre - the caster's) < 1); with a stack under the mouse,
            // failing that, when it sees the stack (🟡 the original aims at the stack's nearest cell, FUN_005F5A20). FUN_00717030 - a blast
            // outside the castle spares the stacks inside it.
            {
                const auto sees = [&]( const int32_t x16, const int32_t y16, const int32_t target ) {
                    int32_t first = -1;
                    if ( CombatMelee::wallState( scene.armies, static_cast<size_t>( acting ), x16, y16, target, &first ) == 2 )
                        return false;
                    if ( first < 0 || first == target )
                        return true;
                    const CombatArmies::Figure & block = scene.armies.figures[static_cast<size_t>( first )];
                    const int64_t cx = block.positionX() + block.size * 8, cy = block.positionY() + block.size * 8;
                    const int64_t sx = caster.positionX() + caster.size * 8, sy = caster.positionY() + caster.size * 8;
                    return ( x16 - cx ) * ( cx - sx ) + ( y16 - cy ) * ( cy - sy ) < 1;
                };
                aim.unseen = !sees( aim.x16, aim.y16, -1 );
                if ( aim.unseen && over >= 0 ) {
                    const CombatArmies::Figure & stack = scene.armies.figures[static_cast<size_t>( over )];
                    aim.unseen = !sees( stack.positionX() + stack.size * 8, stack.positionY() + stack.size * 8, over );
                }
            }
            for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                const CombatArmies::Figure & figure = scene.armies.figures[i];
                if ( !CombatTurns::alive( figure ) || static_cast<int32_t>( i ) == spared )
                    continue;
                if ( CombatSiege::inside( figure.row ) && !CombatSiege::inside( aim.x16 >> 4 ) )
                    continue;
                const int32_t dr = figure.row * 16 + figure.size * 8 - aim.x16, dc = figure.col * 16 + figure.size * 8 - aim.y16;
                const int32_t edge = static_cast<int32_t>( std::sqrt( static_cast<double>( dr * dr + dc * dc ) ) ) - 8 * figure.size;
                if ( edge < radius && spellTargetCheck( spell, i, false ).first ) {
                    aim.targets.push_back( i );
                    aim.enemy = aim.enemy || figure.side != caster.side;
                }
            }
            if ( aim.unseen )
                aim.enemy = false;
            aim.valid = true;
            return aim;
        };
        // The aim under the mouse: the cell there and, for Fire Ring, the living stack there.
        const auto spellAim = [&]( const int32_t spell, const engine4heroes::Point & mouse ) {
            if ( !( layout.battlefield & mouse ) )
                return SpellAim{};
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            const CombatTurns::Cell point = CombatTurns::pointAt( scene.field, static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ),
                                                                  static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY ) );
            if ( point.first < 0 )
                return SpellAim{};
            int32_t over = stackAt( mouse );
            if ( over >= 0 && !CombatTurns::alive( scene.armies.figures[static_cast<size_t>( over )] ) )
                over = -1;
            return spellAimAt( spell, point.first / 16, point.second / 16, over );
        };
        // C7: the enemy a shooting stack would shoot, or -1.
        const auto shotTarget = [&]( const engine4heroes::Point & mouse ) -> int32_t {
            CombatTurns::Cell point;
            const int32_t target = shootMode() ? enemyAt( mouse, point ) : -1;
            // C16c (COMBAT.md 30i), FUN_00570960: a target the castle walls hide cannot be shot (divisor 0).
            if ( target >= 0 && CombatMelee::shotDivisor( scene.armies, scene.obstacleList, static_cast<size_t>( acting ), static_cast<size_t>( target ) ) == 0 )
                return -1;
            return target;
        };
        const auto attackPlace = [&]( const engine4heroes::Point & mouse, int32_t & target ) -> const CombatMelee::Place * {
            CombatTurns::Cell point;
            target = shootMode() ? -1 : enemyAt( mouse, point );
            if ( target < 0 )
                return nullptr;
            if ( attackPlacesFor != target ) {
                attackPlaces = CombatMelee::places( scene.armies, scene.reach, static_cast<size_t>( target ), true ); // later turns too (10i)
                attackPlacesFor = target;
            }
            return CombatMelee::choose( attackPlaces, scene.armies.figures[static_cast<size_t>( target )], point.first, point.second );
        };
        // C16b (COMBAT.md 30h): the castle gate as a melee target - FUN_00627350 with no stack under the mouse takes the cell's attackable
        // object (FUN_005650D0) unless it is the striker's own side's (FUN_0040CEF0: the defenders'), and the place to strike it from
        // (FUN_0056F600, towards its centre). Null when the mouse is not on the standing gate or the acting stack cannot strike it.
        const auto gateCentre = [&]() -> std::pair<int32_t, int32_t> {
            const std::vector<std::pair<int32_t, int32_t>> cells = CombatObstacles::cellsOf( scene.obstacleList[static_cast<size_t>( scene.gate.obstacle )] );
            int64_t r = 0, c = 0;
            for ( const auto & cell : cells ) {
                r += cell.first * 16 + 8;
                c += cell.second * 16 + 8;
            }
            const int64_t n = std::max<int64_t>( static_cast<int64_t>( cells.size() ), 1 );
            return { static_cast<int32_t>( r / n ), static_cast<int32_t>( c / n ) };
        };
        std::vector<CombatMelee::Place> gatePlaces;
        const auto gatePlace = [&]( const engine4heroes::Point & mouse ) -> const CombatMelee::Place * {
            if ( !scene.gate.exists() || scene.gate.destroyed() || shootMode() || shownMode() == 4 || acting < 0 || walk.active() || exchange.active()
                 || scene.reach.figure < 0 || !( layout.battlefield & mouse ) )
                return nullptr;
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            if ( self.side != 0 || !CombatMelee::fights( self ) || stackAt( mouse ) >= 0 )
                return nullptr;
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            const CombatTurns::Cell point = CombatTurns::pointAt( scene.field, static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ),
                                                                  static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY ) );
            if ( point.first < 0 )
                return nullptr;
            const CombatObstacles::Obstacle & gate = scene.obstacleList[static_cast<size_t>( scene.gate.obstacle )];
            const std::vector<std::pair<int32_t, int32_t>> cells = CombatObstacles::cellsOf( gate );
            if ( std::find( cells.begin(), cells.end(), std::make_pair( point.first / 16, point.second / 16 ) ) == cells.end() )
                return nullptr;
            gatePlaces = CombatMelee::gatePlaces( scene.armies, scene.reach, gate, true ); // later turns too (10i)
            const auto [cx, cy] = gateCentre();
            return CombatMelee::chooseAt( gatePlaces, cx, cy, point.first, point.second );
        };
        // C16b: the gate's art for its state and frame (its sprite rebuilt when the art changes), and FUN_00570350's view of it.
        const auto showGate = [&]( const bool newArt ) {
            if ( !scene.gate.exists() )
                return;
            CombatSiege::setGateClosed( !CombatSiege::gateOpen( scene.gate, scene.gateFrames ) );
            if ( scene.gateSprite < 0 )
                return;
            CombatObstacles::Obstacle & gate = scene.obstacleList[static_cast<size_t>( scene.gate.obstacle )];
            if ( newArt ) {
                gate.resource = CombatSiege::gateArt( scene.gate );
                const AdvObject::Model * art = CombatObstacles::objectModel( gate.resource );
                scene.gateFrames = art != nullptr ? art->frameCount() : 0;
                int32_t missing = 0;
                const std::vector<CombatObstacles::Sprite> sprite = CombatObstacles::sprites( scene.field, { gate }, missing );
                if ( !sprite.empty() )
                    scene.obstacles[static_cast<size_t>( scene.gateSprite )] = sprite.front();
            }
            scene.obstacles[static_cast<size_t>( scene.gateSprite )].frame = std::clamp( scene.gate.frame, 0, std::max( scene.gateFrames - 1, 0 ) );
        };
        // C16b: whether a stack's footprint at (row, col) lies on the gate's cells.
        const auto onGate = [&]( const int32_t row, const int32_t col, const int32_t size ) {
            if ( !scene.gate.exists() )
                return false;
            const std::vector<std::pair<int32_t, int32_t>> cells = CombatObstacles::cellsOf( scene.obstacleList[static_cast<size_t>( scene.gate.obstacle )] );
            const std::vector<uint8_t> disk = CombatObstacles::footprint( size );
            for ( int32_t i = 0; i < size; ++i )
                for ( int32_t j = 0; j < size; ++j )
                    if ( disk[static_cast<size_t>( i * size + j )] && std::find( cells.begin(), cells.end(), std::make_pair( row + i, col + j ) ) != cells.end() )
                        return true;
            return false;
        };
        // C10a: the movement points the attacker spent walking up (battlefield +0x314; declared here for the gate's blow too).
        int32_t attackMoved = 0;
        // C16b: a blow on the gate under way (Exchange::swing) - its damage, applied at the swing's key frame.
        int32_t gateBlowDamage = -1;
        bool gateAttack = false; // the acting stack walks up to strike the gate
        int32_t gateAttackAngle = 0;
        const auto startGateBlow = [&]( const int32_t angle, const uint32_t now ) {
            CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            const auto [cx, cy] = gateCentre();
            const int32_t fx = self.positionX() + self.size * 8, fy = self.positionY() + self.size * 8;
            gateBlowDamage = CombatMelee::gateDamage( self, cx, cy, scene.blows, attackMoved );
            // FUN_0056E680: melee_up over the wall (the closed gate counts), when the creature has it.
            std::string action = "melee";
            if ( CombatSiege::wallBetween( fx, fy, cx, cy ) != 0 )
                if ( const AdvActor::Model * actor = self.stack.figure.empty() ? nullptr : AdvActor::combatModel( self.stack.figure ) )
                    if ( actor->group( "melee_up" ) != nullptr )
                        action = "melee_up";
            exchange = CombatMelee::Exchange::swing( scene.armies, static_cast<size_t>( acting ), action, CombatMelee::facingOf( angle ), scene.blows, now );
            numbersShown = 0;
            spellAnimsShown = 0;
            attackMoved = 0;
            exchangeLogged = exchange.log().size();
            scene.reach = CombatTurns::Reach{};
            gateAttack = false;
            std::cout << "  strikes the gate (" << action << "): " << gateBlowDamage << " damage rolled" << std::endl;
        };
        // FUN_005BFF70 at the key frame: the gate takes the blow (at most what is left, at most 50) - its number (white, FUN_00566B60), its
        // flinch or die sound (FUN_005C0D10), and its art when its state changes (destroyed: it falls, FUN_005C0490(3), and blocks no one).
        const auto landGateBlow = [&]( const uint32_t now ) {
            bool changed = false;
            const int32_t taken = CombatSiege::hitGate( scene.gate, gateBlowDamage, changed );
            gateBlowDamage = -1;
            std::cout << "  the gate takes " << taken << " (" << scene.gate.damage << " of " << scene.gate.hitPoints << ", state " << scene.gate.state << ")"
                      << std::endl;
            AudioManager::playSoundResource( CombatSiege::gateSound( scene.gate, scene.gate.destroyed() ? "die" : "flinch" ) );
            if ( combatOptions.damageNumbers && taken > 0 ) {
                const auto [cx, cy] = gateCentre();
                const int32_t z = CombatObstacles::heightAt( scene.field, cx, cy ) + 60;
                const int32_t fieldX = cy - cx + Battlefield::fieldWidth / 2;
                const int32_t fieldY = ( cx + cy ) / 2 - ( CombatObstacles::gridRowCount * 16 - Battlefield::fieldHeight ) / 2 - z + scene.field.viewRaise;
                FloatingNumber number;
                number.colour = 0xFFFFFFFFu; // FUN_005BFF70: white (0xFF, 0xFF, 0xFF)
                number.x = layout.battlefield.x + static_cast<int32_t>( std::lround( fieldX * static_cast<double>( ground.width() ) / Battlefield::fieldWidth ) );
                number.y = layout.battlefield.y + static_cast<int32_t>( std::lround( fieldY * static_cast<double>( ground.height() ) / Battlefield::fieldHeight ) );
                number.start = now;
                number.life = CombatTurns::scaled( 3000 );
                number.text = "-" + std::to_string( taken ); // "-%i", no icon (FUN_00566B60 with -1)
                floats.push_back( number );
            }
            if ( changed ) {
                if ( scene.gate.destroyed() ) {
                    scene.gate.mode = 3;
                    scene.gate.frame = scene.gate.fromFrame = 0;
                    scene.gate.modeStart = now;
                    scene.obstacleList[static_cast<size_t>( scene.gate.obstacle )].blocking = false;
                }
                showGate( true );
            }
        };
        // S4d (COMBAT.md 28e): Sparks (t_spell_sparks) is aimed like a blow - over a stack it may go on (FUN_005B7660) the place to strike it from
        // (FUN_0056F600, the melee places; FUN_0056F900 the sword cursor), within the caster's movement this turn ("too_far.sparks" beyond it,
        // "no_angle.sparks" with no place, "no_enemies.spells" off a stack); the caster walks there (FUN_00867720) and sprays.
        std::vector<CombatMelee::Place> sparksPlaces;
        int32_t sparksPlacesFor = -1;
        // A spells text with the caster (%The_caster / %the_caster), the target (%The_creatures, %the_creatures: "the peasants", a hero's name) and
        // the spell (%Spell_name / %spell_name) filled in.
        const auto spellText = [&]( const std::string & key, const int32_t spell, const int32_t target ) {
            std::string line = Game::Town::stringsText( key );
            const auto nameOf = [&]( const int32_t index ) -> std::string {
                if ( index < 0 )
                    return {};
                const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( index )];
                if ( figure.stack.hero )
                    return figure.stack.heroName;
                const Game::Town::CreatureInfo * creature = Game::Town::creatureInfoById( figure.stack.creature );
                return creature == nullptr ? std::string() : "the " + ( figure.stack.count == 1 ? creature->name : creature->plural );
            };
            const auto capital = []( std::string text ) {
                if ( !text.empty() )
                    text[0] = static_cast<char>( std::toupper( static_cast<unsigned char>( text[0] ) ) );
                return text;
            };
            const std::string caster = nameOf( acting ), creatures = nameOf( target ), spellName = Game::Spells::info( spell ).name;
            for ( const auto & [token, value] : std::vector<std::pair<std::string, std::string>>{ { "%The_caster", capital( caster ) }, { "%the_caster", caster },
                                                                                                { "%The_creatures", capital( creatures ) }, { "%the_creatures", creatures },
                                                                                                { "%Spell_name", spellName }, { "%spell_name", spellName } } )
                line = replaceAll( line, token, value );
            return line;
        };
        const auto sparksPlace = [&]( const engine4heroes::Point & mouse, int32_t & target, std::string & refusal ) -> const CombatMelee::Place * {
            refusal.clear();
            target = stackAt( mouse );
            if ( acting < 0 || target < 0 || !CombatTurns::alive( scene.armies.figures[static_cast<size_t>( target )] ) ) {
                target = -1;
                refusal = "=" + spellText( "no_enemies.spells", 14, -1 );
                return nullptr;
            }
            if ( const auto check = spellTargetCheck( 14, static_cast<size_t>( target ) ); !check.first ) {
                refusal = "=" + check.second;
                return nullptr;
            }
            if ( scene.reach.figure != acting ) {
                refusal = "=" + spellText( "no_angle.sparks", 14, target );
                return nullptr;
            }
            if ( sparksPlacesFor != target ) {
                sparksPlaces = CombatMelee::places( scene.armies, scene.reach, static_cast<size_t>( target ), true );
                sparksPlacesFor = target;
            }
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            const CombatTurns::Cell point = CombatTurns::pointAt( scene.field, static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ),
                                                                  static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY ) );
            const CombatMelee::Place * place = CombatMelee::choose( sparksPlaces, scene.armies.figures[static_cast<size_t>( target )], point.first, point.second );
            if ( place == nullptr ) {
                refusal = "=" + spellText( "no_angle.sparks", 14, target );
                return nullptr;
            }
            if ( scene.reach.turnsTo( place->row, place->col ) > 1 ) {
                refusal = "=" + spellText( "too_far.sparks", 14, target );
                return nullptr;
            }
            return place;
        };
        // FUN_00866160: the stacks the spray takes from the caster at (row, col) facing `angle` - the cells of a disk of its size + 6 round it (3 past
        // its edge; FUN_005FC9C0) whose centre lies within 90 degrees of the facing (FUN_0051EE70 / FUN_0051EDA0, the facing x 45), the stacks on them
        // but the caster that Sparks (0x0E) may go on, friend or foe.
        const auto sparksVictims = [&]( const int32_t row, const int32_t col, const int32_t angle ) {
            std::vector<size_t> victims;
            if ( acting < 0 )
                return victims;
            const CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
            const int32_t span = caster.size + 6;
            const std::vector<uint8_t> disk = CombatObstacles::footprint( span );
            const int32_t facing = ( ( angle % 360 + 360 + 22 ) / 45 % 8 ) * 45;
            const int32_t centreRow = row * 16 + caster.size * 8, centreCol = col * 16 + caster.size * 8;
            for ( int32_t r = 0; r < span; ++r )
                for ( int32_t c = 0; c < span; ++c ) {
                    if ( static_cast<size_t>( r * span + c ) >= disk.size() || !disk[static_cast<size_t>( r * span + c )] )
                        continue;
                    const int32_t cellRow = row - 3 + r, cellCol = col - 3 + c;
                    int32_t difference = std::abs( CombatMelee::angleOf( cellRow * 16 + 8 - centreRow, cellCol * 16 + 8 - centreCol ) - facing ) % 360;
                    if ( difference > 180 )
                        difference = 360 - difference;
                    if ( difference * 2 >= 0xB5 )
                        continue;
                    for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                        const CombatArmies::Figure & other = scene.armies.figures[i];
                        const int32_t dr = cellRow - other.row, dc = cellCol - other.col;
                        if ( static_cast<int32_t>( i ) == acting || !CombatTurns::alive( other ) || dr < 0 || dc < 0 || dr >= other.size || dc >= other.size
                             || !CombatObstacles::footprint( other.size )[static_cast<size_t>( dr * other.size + dc )] )
                            continue;
                        if ( std::find( victims.begin(), victims.end(), i ) == victims.end() && spellTargetCheck( 14, i, false ).first )
                            victims.push_back( i );
                    }
                }
            return victims;
        };
        // The spray once the caster stands in its place: walked there first, the angle kept until it arrives.
        int32_t sparksAngle = -1;
        // FUN_0056EF40: the blow begins (the acting stack in its place).
        // C10a: the movement points the attacker spent walking up (battlefield +0x314: charging, first strike) and where it
        // stood before (Strike and Return goes back there, FUN_0056EBC0).
        CombatTurns::Cell attackStart{ -1, -1 };
        const auto startExchange = [&]( const int32_t target, const uint32_t now ) {
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            exchange = CombatMelee::Exchange( scene.armies, static_cast<size_t>( acting ), static_cast<size_t>( target ), CombatTurns::turnKey( self ),
                                              scene.blows, now, attackMoved );
            numbersShown = 0;
            spellAnimsShown = 0;
            attackMoved = 0;
            for ( const std::string & line : exchange.log() )
                std::cout << "  " << line << std::endl;
            exchangeLogged = exchange.log().size();
            scene.reach = CombatTurns::Reach{};
            attackTarget = -1;
        };
        // FUN_005695B0: the shot begins.
        const auto startShot = [&]( const int32_t target, const uint32_t now ) {
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            exchange = CombatMelee::Exchange( scene.armies, scene.obstacleList, static_cast<size_t>( acting ), static_cast<size_t>( target ),
                                              CombatTurns::turnKey( self ), scene.blows, now );
            numbersShown = 0;
            spellAnimsShown = 0;
            for ( const std::string & line : exchange.log() )
                std::cout << "  " << line << std::endl;
            exchangeLogged = exchange.log().size();
            scene.reach = CombatTurns::Reach{};
        };
        // An exchange over: the rest of its log and numbers, then - after the turn's poison (C10c) the stack's turn goes on (or
        // ends with it dead); after a blow, FUN_0056EBC0's Strike and Return (a stack in that mode with the ability walks back to
        // where it stood) or the next stack.
        // FUN_0056EBC0's tail: Strike and Return - a stack in that mode with the ability walks back to where it stood - or the next
        // stack. `fleeWalk`: the walk under way is a Fear victim running (C10f), after which this follows.
        bool fleeWalk = false;
        const auto afterBlows = [&]( const uint32_t now ) {
            CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            std::vector<CombatTurns::Cell> back;
            if ( self.mode == 1 && CombatMelee::hasAbility( self, "strike_and_return" ) && CombatTurns::alive( self ) && attackStart.first >= 0
                 && ( self.row != attackStart.first || self.col != attackStart.second ) ) {
                back = CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList ).path( attackStart.first, attackStart.second );
                std::cout << "  returns to " << attackStart.first << "," << attackStart.second << " (" << back.size() << " cells)" << std::endl;
            }
            attackStart = { -1, -1 };
            if ( back.size() > 1 ) {
                CombatEffects::release( scene.armies, static_cast<size_t>( acting ) ); // C10f: a mantis that moves lets go
                walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( back ), now );
            }
            else
                endTurn( now );
        };
        const auto finishExchange = [&]( const uint32_t now ) {
            if ( gateBlowDamage >= 0 )
                landGateBlow( now ); // C16b: a swing without a key frame lands as it ends
            scene.missiles.clear();
            for ( size_t i = exchangeLogged; i < exchange.log().size(); ++i )
                std::cout << "  " << exchange.log()[i] << std::endl;
            spawnNumbers( exchange, now );
            const int32_t fleeing = exchange.fleeing();
            exchange = CombatMelee::Exchange{};
            if ( spellTick ) {
                spellTick = false;
                endTurn( now );
                return;
            }
            if ( poisonTick || regenerationTick ) {
                const bool poisonNext = regenerationTick; // C10d: after regenerating, the poison
                poisonTick = false;
                regenerationTick = false;
                if ( acting >= 0 && CombatTurns::alive( scene.armies.figures[static_cast<size_t>( acting )] ) )
                    beginTurn( now, poisonNext );
                else
                    endTurn( now );
                return;
            }
            // C10f, FUN_007D83A0: the bone dragon's Fear - its target runs to the farthest place it reaches below 601 movement
            // points within 20 degrees of straight away from the attacker (one of the ties by draw(target, attacker, 0x1D)),
            // "Panic" on the panel; Strike and Return comes after.
            if ( fleeing >= 0 && acting >= 0 ) {
                CombatArmies::Figure & runner = scene.armies.figures[static_cast<size_t>( fleeing )];
                const CombatArmies::Figure & scarer = scene.armies.figures[static_cast<size_t>( acting )];
                if ( CombatMelee::fights( runner ) && CombatEffects::canAffect( runner, CombatEffects::PANIC ) && !runner.hasEffect( CombatEffects::BIND )
                     && !runner.hasEffect( CombatEffects::FROZEN ) ) {
                    const CombatTurns::Reach away = CombatTurns::search( scene.armies, static_cast<size_t>( fleeing ), scene.obstacleList );
                    const int32_t fromRow = scarer.row * 16 + scarer.size * 8, fromCol = scarer.col * 16 + scarer.size * 8;
                    const int32_t atRow = runner.row * 16 + runner.size * 8, atCol = runner.col * 16 + runner.size * 8;
                    const int32_t direction = CombatMelee::angleOf( atRow - fromRow, atCol - fromCol );
                    std::vector<CombatTurns::Cell> best;
                    uint32_t bestCost = 0;
                    const std::vector<std::pair<int32_t, int32_t>> & rows = CombatObstacles::gridRows();
                    for ( int32_t row = 0; row < static_cast<int32_t>( rows.size() ); ++row )
                        for ( int32_t col = rows[static_cast<size_t>( row )].first; col < rows[static_cast<size_t>( row )].second; ++col ) {
                            if ( !away.reachable( row, col ) || ( row == runner.row && col == runner.col ) )
                                continue;
                            const uint32_t cost = away.cost[static_cast<size_t>( CombatTurns::cellIndex( row, col ) )];
                            if ( cost == 0 || cost >= 0x259 )
                                continue;
                            const int32_t angle = CombatMelee::angleOf( row - runner.row, col - runner.col );
                            const int32_t difference = std::abs( angle - direction ) % 360;
                            if ( std::min( difference, 360 - difference ) >= 21 || cost < bestCost )
                                continue;
                            if ( cost > bestCost )
                                best.clear();
                            bestCost = cost;
                            best.emplace_back( row, col );
                        }
                    if ( !best.empty() ) {
                        playSpell( fleeing, CombatEffects::PANIC, now );
                        const CombatTurns::Cell to = best[static_cast<size_t>( scene.blows( runner.id, scarer.id, 0x1D ) % static_cast<int32_t>( best.size() ) )];
                        std::vector<CombatTurns::Cell> path = away.path( to.first, to.second );
                        std::cout << "  " << ( runner.side == 0 ? "attacker" : "defender" ) << " slot " << runner.slot << " flees to " << to.first << "," << to.second
                                  << " (cost " << bestCost << ", " << best.size() << " places)" << std::endl;
                        if ( path.size() > 1 ) {
                            postMessage( fleeing, "=" + Game::Spells::info( CombatEffects::PANIC ).name, now );
                            CombatEffects::release( scene.armies, static_cast<size_t>( fleeing ) );
                            walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( fleeing ), std::move( path ), now );
                            fleeWalk = true;
                            return;
                        }
                    }
                }
            }
            afterBlows( now );
        };
        // C13c (AI.md 3n): FUN_005E2060 for the played side while Auto Combat plays it - once a battle, when the computer's rule would give
        // up (CombatAi::givesUp), it suggests it: suggest_surrender.misc (%surrender_cost, %town_name) when surrender is possible; refused or
        // impossible, suggest_retreat_after_refusal.misc / suggest_retreat.misc (%town_name) when retreat is. 1 retreat, 2 surrender, 0 go on.
        // A computer player's own retreat / surrender: enemyGivesUp (C17e).
        bool giveUpAsked = false;
        const auto suggestGiveUp = [&]() -> int32_t {
            if ( quick || !autoCombat || giveUpAsked || acting < 0 )
                return 0;
            const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
            if ( self.side != 0 || scene.armies.sides[0].computer
                 || !CombatAi::givesUp( scene.armies, scene.obstacleList, static_cast<size_t>( acting ), scene.blows, false ) )
                return 0;
            giveUpAsked = true;
            const Game::CombatArmy & side = scene.armies.sides[0];
            const bool hero = std::any_of( scene.armies.figures.begin(), scene.armies.figures.end(),
                                           []( const CombatArmies::Figure & f ) { return f.side == 0 && f.stack.hero && CombatTurns::alive( f ); } );
            const int32_t cost = surrenderCost( scene.armies, 0 );
            const bool canSurrender = scene.armies.sides[1].player < 6 && side.surrenderStatus == 0 && !side.retreatTown.empty() && cost <= side.gold && shackled().empty();
            const bool canRetreat = hero && side.retreatStatus == 0 && !side.retreatTown.empty() && shackled().empty(); // ARTIFACTS.md 8b: not shackled
            const auto ask = [&]( const char * key ) {
                const std::string question
                    = replaceAll( replaceAll( Game::Town::stringsText( key ), "%surrender_cost", std::to_string( cost ) ), "%town_name", side.retreatTown );
                std::cout << "  Suggestion: " << question << std::endl;
                const bool yes = std::getenv( "H4_AUTO_YES" ) != nullptr || Game::askAdventureQuestion( "", question );
                std::cout << "  " << key << ( yes ? ": yes" : ": no" ) << std::endl;
                return yes;
            };
            std::cout << "  the computer would give up (surrender " << ( canSurrender ? "possible" : "impossible" ) << ", retreat "
                      << ( canRetreat ? "possible" : "impossible" ) << ")" << std::endl;
            if ( canSurrender && ask( "suggest_surrender.misc" ) )
                return 2;
            if ( canRetreat && ask( canSurrender ? "suggest_retreat_after_refusal.misc" : "suggest_retreat.misc" ) )
                return 1;
            return 0;
        };
        // C17e (AI.md 3n step 5, COMBAT.md 32): FUN_005E2060 for the computer's side when it is a player's hero army - once a battle, when
        // CombatAi::givesUp says so (as a computer player: never on Easy, every other time on Normal). It may surrender (a town to go to and the
        // gold, FUN_0057B1F0): FUN_005E1CB0 - when its heroes' best Charm (0x1A) / Diplomacy (0x14) mastery beats every one of the played side's
        // (FUN_00579780) the surrender is forced, forced_surrender.combat (%Hero_name, %skill_name, %his, %surrender_cost), else the played side
        // is asked request_surrender.misc (%town_name, %surrender_cost); taken, it surrenders (FUN_00579A30: the cost moves to the winner) - 6.
        // Otherwise, with a hero and a town (FUN_0057A5B0), it retreats without a question (FUN_00633390(5)) - 5. 0: it fights on.
        bool enemyGiveUpAsked = false;
        const auto enemyGivesUp = [&]() -> int32_t {
            if ( enemyGiveUpAsked || acting < 0 || scene.armies.figures[static_cast<size_t>( acting )].side != 1 )
                return 0;
            const Game::CombatArmy & side = scene.armies.sides[1];
            if ( !side.computer || side.player >= 6 )
                return 0;
            const CombatArmies::Figure * leader = nullptr;
            for ( const CombatArmies::Figure & figure : scene.armies.figures )
                if ( figure.side == 1 && figure.stack.hero && CombatTurns::alive( figure ) && leader == nullptr )
                    leader = &figure;
            if ( leader == nullptr || !CombatAi::givesUp( scene.armies, scene.obstacleList, static_cast<size_t>( acting ), scene.blows, true ) )
                return 0;
            enemyGiveUpAsked = true;
            const int32_t cost = surrenderCost( scene.armies, 1 );
            const bool canSurrender = side.surrenderStatus == 0 && !side.retreatTown.empty() && cost <= side.gold && shackled().empty();
            const bool canRetreat = side.retreatStatus == 0 && !side.retreatTown.empty() && shackled().empty(); // C16e: a town's defender never retreats
            std::cout << "  the enemy would give up (surrender " << ( canSurrender ? "possible" : "impossible" ) << ", cost " << cost << ")" << std::endl;
            if ( canSurrender ) {
                // FUN_005797E0: a side's best Charm / Diplomacy mastery among its living heroes, and the hero.
                const auto best = [&]( const int32_t which, const CombatArmies::Figure ** who, int32_t * skill ) {
                    int32_t mastery = -1;
                    for ( const CombatArmies::Figure & figure : scene.armies.figures )
                        if ( figure.side == which && figure.stack.hero && CombatTurns::alive( figure ) )
                            for ( const auto & [id, level] : { std::pair<int32_t, int32_t>{ 0x1A, figure.stack.charm }, { 0x14, figure.stack.diplomacy } } )
                                if ( level > mastery ) {
                                    mastery = level;
                                    if ( who != nullptr )
                                        *who = &figure;
                                    if ( skill != nullptr )
                                        *skill = id;
                                }
                    return mastery;
                };
                const CombatArmies::Figure * persuader = leader;
                int32_t skill = 0x14;
                const int32_t own = best( 1, &persuader, &skill );
                const bool forced = own >= 0 && best( 0, nullptr, nullptr ) < own;
                std::string text = Game::Town::stringsText( forced ? "forced_surrender.combat" : "request_surrender.misc" );
                for ( const auto & [token, value] : std::vector<std::pair<std::string, std::string>>{
                          { "%Hero_name", persuader->stack.heroName }, { "%hero_name", persuader->stack.heroName },
                          { "%skill_name", forced ? Game::skillName( skill, own ) : std::string() }, { "%his", persuader->stack.female ? "her" : "his" },
                          { "%surrender_cost", std::to_string( cost ) }, { "%town_name", side.retreatTown } } )
                    text = replaceAll( text, token, value );
                std::cout << "  " << ( forced ? "Forced: " : "Request: " ) << text << std::endl;
                bool accepted = true;
                if ( std::getenv( "H4_AUTO_YES" ) == nullptr ) {
                    if ( forced )
                        Game::showAdventureMessage( "", text, {} );
                    else
                        accepted = Game::askAdventureQuestion( "", text );
                }
                if ( accepted )
                    return 6;
            }
            return canRetreat ? 5 : 0;
        };
        // C13a / C13b (COMBAT.md 26, AI.md 3): the computer's turn for the acting stack - heroes4.exe's battle AI (FUN_00573EF0 -> FUN_005E0F00),
        // CombatAi::choose. The same turn is Auto Combat's (C14).
        // S8: the spells the acting computer stack may cast (made below, with the cast functions) and the cast of the one chosen.
        std::function<std::vector<CombatAi::SpellCandidate>()> spellCandidates;
        std::function<void( const CombatAi::SpellCandidate &, uint32_t )> castCandidate;
        const auto autoTurn = [&]( const uint32_t now ) {
            if ( acting < 0 )
                return;
            const size_t me = static_cast<size_t>( acting );
            CombatArmies::Figure & self = scene.armies.figures[me];
            if ( enemyFrozen && scene.armies.sides[static_cast<size_t>( self.side )].computer ) {
                std::cout << "  frozen: the computer passes its turn" << std::endl;
                scene.reach = CombatTurns::Reach{};
                endTurn( now );
                return;
            }
            scene.reach = CombatTurns::search( scene.armies, me, scene.obstacleList );
            std::vector<size_t> enemies;
            for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                if ( scene.armies.figures[i].side != self.side && CombatTurns::alive( scene.armies.figures[i] ) )
                    enemies.push_back( i );
            if ( enemies.empty() ) {
                endTurn( now );
                return;
            }
            // S4c: those under Sanctuary (or beyond a coward) cannot be struck or shot; with none other, it defends.
            enemies.erase( std::remove_if( enemies.begin(), enemies.end(), [&]( const size_t i ) { return CombatEffects::attackBlocked( self, scene.armies.figures[i] ); } ),
                           enemies.end() );
            if ( enemies.empty() ) {
                std::cout << "  the computer defends (no enemy it may attack)" << std::endl;
                self.defending = true;
                endTurn( now );
                return;
            }
            // C13b (AI.md 3): heroes4.exe's scoring (combat_ai.cpp, CombatAi::choose) picks melee, walking towards an enemy, a shot,
            // waiting or defending.
            // S8: with spell points and spells, its spells are candidates too.
            std::vector<CombatAi::SpellCandidate> spells;
            if ( spellCandidates && !castThisTurn )
                spells = spellCandidates();
            const CombatAi::Decision decision = CombatAi::choose( scene.armies, scene.obstacleList, me, scene.blows, spells.empty() ? nullptr : &spells );
            std::cout << "  the computer " << decision.why << std::endl;
            switch ( decision.kind ) {
            case CombatAi::Decision::Kind::CAST:
                if ( castCandidate && decision.spell >= 0 && static_cast<size_t>( decision.spell ) < spells.size() ) {
                    castCandidate( spells[static_cast<size_t>( decision.spell )], now );
                    return;
                }
                break;
            case CombatAi::Decision::Kind::SHOOT:
                startShot( decision.target, now );
                return;
            case CombatAi::Decision::Kind::MELEE: {
                const CombatMelee::Place & strike = decision.place;
                attackMoved = static_cast<int32_t>( scene.reach.cost[static_cast<size_t>( CombatTurns::cellIndex( strike.row, strike.col ) )] );
                attackStart = { self.row, self.col };
                std::vector<CombatTurns::Cell> path = scene.reach.path( strike.row, strike.col );
                if ( path.size() > 1 ) {
                    CombatEffects::release( scene.armies, me );
                    walk = CombatTurns::Walk( scene.armies, me, std::move( path ), now );
                    scene.reach = CombatTurns::Reach{};
                    attackTarget = decision.target;
                }
                else {
                    startExchange( decision.target, now );
                }
                return;
            }
            case CombatAi::Decision::Kind::MOVE: {
                std::vector<CombatTurns::Cell> path = scene.reach.thisTurn( decision.row, decision.col );
                if ( path.size() > 1 ) {
                    CombatEffects::release( scene.armies, me );
                    walk = CombatTurns::Walk( scene.armies, me, std::move( path ), now );
                    scene.reach = CombatTurns::Reach{};
                    return;
                }
                break;
            }
            case CombatAi::Decision::Kind::WAIT:
                // FUN_00572EA0, as the panel's Wait.
                postMessage( acting, "combat_action.wait", now );
                self.waited = true;
                scene.reach = CombatTurns::Reach{};
                startTurn( now );
                return;
            case CombatAi::Decision::Kind::DEFEND:
                break;
            }
            self.defending = true;
            endTurn( now );
        };
        // S1: the hero casts `castingSpell` on the stack `picked`: the spell points spent, the resist roll, the effect and its animation, the message; the hero's turn is over.
        // S5 (COMBAT.md 28i): a new stack of `count` creatures for `side` placed next to the stack `near` (FUN_0087BAC0's rule as castSummon's: the places
        // its footprint fits nearest the stack, within 4 cells of the nearest, one drawn), slot -1 (it leaves with the battle), the spell's effect on it.
        // Returns its index, -1 when there is no room.
        const auto newStackNear = [&]( const int32_t creatureId, const int32_t count, const int32_t side, const size_t near, const int32_t spell, const int32_t power ) -> int32_t {
            const Game::Town::CreatureInfo * creature = Game::Town::creatureInfoById( creatureId );
            if ( creature == nullptr || count <= 0 )
                return -1;
            CombatArmies::Figure figure;
            figure.side = side;
            figure.slot = -1;
            figure.stack.creature = creatureId;
            figure.stack.count = count;
            figure.stack.figure = AdvActor::creatureCombatResource( creatureId );
            figure.stack.speed = creature->speed;
            figure.stack.movement = creature->move * 100;
            if ( const AdvActor::Model * actor = figure.stack.figure.empty() ? nullptr : AdvActor::combatModel( figure.stack.figure ) ) {
                figure.size = std::max( actor->combatSize, 1 );
                figure.height = actor->combatHeight;
            }
            figure.stack.flying = CombatMelee::hasAbility( figure, "flying" );
            figure.stack.ranged = CombatMelee::hasAbility( figure, "ranged" );
            figure.stack.moraleImmune = CombatMelee::hasAbility( figure, "undead" ) || CombatMelee::hasAbility( figure, "mechanical" );
            figure.shots = figure.stack.ranged ? creature->shots : 0;
            figure.startCount = count;
            figure.facing = side == 0 ? AdvActor::NE : AdvActor::SW;
            for ( const CombatArmies::Figure & other : scene.armies.figures )
                if ( other.side == side && other.slot >= 0 ) {
                    figure.colour = other.colour;
                    break;
                }
            int32_t lastId = 0;
            for ( const CombatArmies::Figure & other : scene.armies.figures )
                lastId = std::max( lastId, other.id );
            figure.id = lastId + 1;
            CombatEffects::prepare( figure );
            figure.effects.push_back( { spell, 0, power } );
            scene.armies.figures.push_back( figure );
            const size_t index = scene.armies.figures.size() - 1;
            scene.armies.figures[index].row = -100;
            scene.armies.figures[index].col = -100;
            const CombatTurns::Reach where = CombatTurns::search( scene.armies, index, scene.obstacleList );
            const CombatArmies::Figure & by = scene.armies.figures[near];
            const int32_t cx = by.row * 16 + by.size * 8, cy = by.col * 16 + by.size * 8, half = figure.size * 8;
            std::vector<std::tuple<int32_t, int32_t, int32_t>> spots;
            const auto & rows = CombatObstacles::gridRows();
            for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r )
                for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c ) {
                    const int32_t at = CombatTurns::cellIndex( r, c );
                    if ( at < 0 || !where.standable[static_cast<size_t>( at )] )
                        continue;
                    const double dx = r * 16 + half - cx, dy = c * 16 + half - cy;
                    spots.emplace_back( r, c, static_cast<int32_t>( std::sqrt( dx * dx + dy * dy ) ) );
                }
            int32_t nearest = std::numeric_limits<int32_t>::max();
            for ( const auto & spot : spots )
                nearest = std::min( nearest, std::get<2>( spot ) );
            spots.erase( std::remove_if( spots.begin(), spots.end(), [nearest]( const auto & spot ) { return std::get<2>( spot ) > nearest + 0x40; } ), spots.end() );
            if ( spots.empty() ) {
                scene.armies.figures.pop_back();
                return -1;
            }
            scene.blows.addObject();
            const auto & spot = spots[static_cast<size_t>( scene.blows( figure.id, by.id, 0x10 ) ) % spots.size()];
            scene.armies.figures[index].row = std::get<0>( spot );
            scene.armies.figures[index].col = std::get<1>( spot );
            return static_cast<int32_t>( index );
        };
        // S5 (COMBAT.md 28i): the spells with an apply of their own (FUN_006142C0's classes) - `caster` puts `spell` with `power` on `picked`, after its resist
        // roll. 0: not one of them (the plain effect goes on); 1: done; 2: done with an exchange playing (the turn ends after it).
        const auto applySpecial = [&]( const size_t casterIndex, const size_t picked, const int32_t spell, const int32_t power, const uint32_t now ) -> int32_t {
            CombatArmies::Figure & caster = scene.armies.figures[casterIndex];
            CombatArmies::Figure & target = scene.armies.figures[picked];
            CombatMelee::Numbers numbers;
            const int32_t hp = !target.stack.hero && CombatMelee::numbers( target, numbers ) ? std::max( numbers.hitPoints, 1 ) : 1;
            const std::string where = std::string( target.side == 0 ? "attacker" : "defender" ) + " slot " + std::to_string( target.slot );
            const auto playExchange = [&]() {
                numbersShown = 0;
                spellAnimsShown = 0;
                for ( const std::string & line : exchange.log() )
                    std::cout << "  " << line << std::endl;
                exchangeLogged = exchange.log().size();
                return 2;
            };
            switch ( spell ) {
            case 0x38: // Heal and the hero's Heal (t_heal +0x20 FUN_0061C650): the top creature's wounds by the power (FUN_0061C190), then Poison, Stun and
            case 0x8B: // Plague are gone
            case 8: { // Bind Wound: the wounds only (🟡 its class not traced)
                if ( spell != 8 )
                    for ( const int32_t gone : { CombatEffects::POISON, CombatEffects::STUN, CombatEffects::PLAGUE } )
                        CombatEffects::remove( target, gone );
                if ( spell != 8 )
                    target.poison = 0;
                std::cout << "    " << where << ": heals " << std::min( power, target.wounds ) << " of " << target.wounds << " wounds" << std::endl;
                exchange = CombatMelee::Exchange::spellHeal( scene.armies, casterIndex, picked, spell, power, false, scene.blows, now );
                return playExchange();
            }
            case 0x85: { // Resurrection (t_resurrection_spell +0x20 FUN_00804020): the power in hit points, the dead back (a dead stack stands)
                std::cout << "    " << where << ": resurrects " << power << " hit points" << std::endl;
                exchange = CombatMelee::Exchange::spellHeal( scene.armies, casterIndex, picked, spell, power, true, scene.blows, now );
                return playExchange();
            }
            case 0x23: { // Exorcism (t_exorcism +0x20 FUN_0061CA30): every curse that can be dispelled is lifted
                target.effects.erase( std::remove_if( target.effects.begin(), target.effects.end(),
                                                      []( const CombatArmies::Figure::SpellEffect & e ) {
                                                          const Game::Spells::Info & i = Game::Spells::info( e.spell );
                                                          return i.curse && !i.cannotBeDispelled;
                                                      } ),
                                      target.effects.end() );
                playSpell( static_cast<int32_t>( picked ), spell, now );
                std::cout << "    " << where << ": curses lifted" << std::endl;
                return 1;
            }
            case 5: { // Banish (t_banish +0x1C FUN_0061B600): the power less the resistance, in whole creatures (rounded down to their hit points)
                const int32_t damage = CombatEffects::spellDamage( target, &caster, power, spell ) / hp * hp;
                std::cout << "    " << where << ": banishes " << damage / hp << std::endl;
                if ( damage <= 0 )
                    return 1;
                CombatSounds::spell( spell );
                exchange = CombatMelee::Exchange( scene.armies, picked, spell, damage, scene.blows, now );
                return playExchange();
            }
            case 0x36: { // Hand of Death (t_hand_of_death +0x1C FUN_0061D640): that many creatures die outright (FUN_005F3CB0), at most the stack
                const int32_t kills = std::min( std::max( power, 1 ), target.stack.count );
                const int32_t damage = ( kills - 1 ) * hp + std::max( 1, hp - target.wounds );
                std::cout << "    " << where << ": " << kills << " killed" << std::endl;
                CombatSounds::spell( spell );
                exchange = CombatMelee::Exchange( scene.armies, picked, spell, damage, scene.blows, now );
                return playExchange();
            }
            case CombatEffects::POISON: { // Poison (t_poison_spell +0x1C FUN_0061B980): the power less the resistance each turn until the battle ends
                const int32_t damage = CombatEffects::spellDamage( target, &caster, power, spell );
                CombatEffects::add( target, CombatEffects::POISON, target.active, damage );
                target.poison = std::max( target.poison, damage );
                playSpell( static_cast<int32_t>( picked ), spell, now );
                std::cout << "    " << where << ": poisoned, " << damage << " a turn" << std::endl;
                return 1;
            }
            case 0x3C: { // Holy Water (a potion): on the caster Death Ward and Bless, thrown at another the Holy Word's damage (🟡 its class not traced)
                if ( picked == casterIndex ) {
                    CombatEffects::add( target, CombatEffects::DEATH_WARD, target.active, power );
                    CombatEffects::add( target, CombatEffects::BLESS, target.active, power );
                    playSpell( static_cast<int32_t>( picked ), CombatEffects::BLESS, now );
                    return 1;
                }
                const int32_t damage = CombatEffects::spellDamage( target, &caster, power, CombatEffects::HOLY_WORD );
                if ( damage <= 0 )
                    return 1;
                exchange = CombatMelee::Exchange( scene.armies, picked, CombatEffects::HOLY_WORD, damage, scene.blows, now );
                return playExchange();
            }
            case 0x2E: // Flight: it flies until the battle ends
                CombatEffects::add( target, spell, target.active, power );
                target.stack.flying = true;
                playSpell( static_cast<int32_t>( picked ), spell, now );
                return 1;
            case 0: // Acid (t_acid, a thrown potion, FUN_00806C80): on a dead stack its bodies are destroyed - none can be raised
                if ( target.stack.count == 0 ) {
                    target.lostForGood = target.startCount;
                    playSpell( static_cast<int32_t>( picked ), spell, now );
                    std::cout << "    " << where << ": its dead destroyed" << std::endl;
                    return 1;
                }
                return 0;
            case 0x96: // Steal Enchantment (t_steal_enchantment +0x1C FUN_008786D0): one blessing that can be dispelled goes to one of the caster's stacks
            case 0x95: { // Steal All Enchantments (FUN_00878950, on every enemy - the army spell)
                std::vector<CombatArmies::Figure::SpellEffect> stolen;
                for ( const CombatArmies::Figure::SpellEffect & effect : target.effects ) {
                    const Game::Spells::Info & i = Game::Spells::info( effect.spell );
                    if ( i.blessing && !i.cannotBeDispelled )
                        stolen.push_back( effect );
                }
                if ( spell == 0x96 && stolen.size() > 1 )
                    stolen = { stolen[static_cast<size_t>( scene.blows( target.id, caster.id, 0x13 ) ) % stolen.size()] };
                std::vector<size_t> friends;
                for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                    if ( scene.armies.figures[i].side == caster.side && CombatTurns::alive( scene.armies.figures[i] ) )
                        friends.push_back( i );
                for ( const CombatArmies::Figure::SpellEffect & effect : stolen ) {
                    CombatEffects::remove( target, effect.spell );
                    if ( friends.empty() )
                        continue;
                    CombatArmies::Figure & to = scene.armies.figures[friends[static_cast<size_t>( scene.blows( caster.id, target.id, 0x14 ) ) % friends.size()]];
                    CombatEffects::add( to, effect.spell, to.active, effect.power );
                    playSpell( static_cast<int32_t>( &to - scene.armies.figures.data() ), effect.spell, now );
                    std::cout << "    " << Game::Spells::info( effect.spell ).name << " stolen from " << where << std::endl;
                }
                playSpell( static_cast<int32_t>( picked ), 0x96, now );
                return 1;
            }
            case 0x12: // Phantom Image (t_summon_phantom +0x20 FUN_0087D050) and Create Illusion: a copy of the creature on the caster's side, its power in
            case 0x40: { // hit points (at least one creature), counting as mechanical (FUN_005EDCC0 case 0x2A), gone with the battle
                if ( target.stack.hero )
                    return 1;
                const int32_t count = std::clamp( power / hp, 1, std::max( target.stack.count, 1 ) );
                const int32_t copy = newStackNear( target.stack.creature, count, caster.side, picked, spell, power );
                std::cout << "    " << where << ": " << ( copy < 0 ? std::string( "no room for the copy" ) : std::to_string( count ) + " copied" ) << std::endl;
                if ( copy >= 0 ) {
                    scene.fadeIn[copy] = now;
                    playSpell( copy, spell, now );
                }
                return 1;
            }
            case 2: // Animate Dead (t_animate_dead +0x20 FUN_008058F0): the power in hit points of the stack's dead raised, for the battle
            case 0x18: // Death Call: the same, the raised fighting for the caster
            case 0x7C: // Raise Ghost / Raise Skeletons / Raise Vampires (t_raise_undead): that many ghosts, skeletons or vampires from the dead -
            case 0x7D: // not more than the dead's hit points nor their number
            case 0x7E: {
                const int32_t deadPool = std::max( 0, target.startCount - target.lostForGood - target.stack.count );
                const Game::Town::CreatureInfo * raisedInfo = spell >= 0x7C ? Game::Town::summonedCreature( spell ) : Game::Town::creatureInfoById( target.stack.creature );
                if ( raisedInfo == nullptr || deadPool == 0 )
                    return 1;
                const int32_t raisedHp = std::max( raisedInfo->hitPoints, 1 );
                int32_t count = std::min( power / raisedHp, deadPool );
                if ( spell >= 0x7C )
                    count = std::min( count, deadPool * hp / raisedHp );
                count = std::max( count, power >= raisedHp ? 1 : 0 );
                if ( count <= 0 )
                    return 1;
                const bool ownStack = spell == 2 && target.side == caster.side;
                if ( ownStack ) {
                    // Animate Dead on the caster's own stack raises them back into it; they vanish when the battle ends (🟡 FUN_008058F0's merge
                    // branch read as this).
                    std::cout << "    " << where << ": animates " << count << std::endl;
                    target.vanishing += std::min( count, deadPool );
                    exchange = CombatMelee::Exchange::spellHeal( scene.armies, casterIndex, picked, spell, count * raisedHp, true, scene.blows, now );
                    return playExchange();
                }
                target.lostForGood += count; // these bodies are used
                const int32_t raised = newStackNear( raisedInfo->id, count, caster.side, picked, spell, power );
                std::cout << "    " << where << ": " << count << " " << raisedInfo->plural << ( raised < 0 ? " - no room" : " raised" ) << std::endl;
                if ( raised < 0 ) {
                    target.lostForGood -= count;
                    return 1;
                }
                scene.fadeIn[raised] = now;
                playSpell( raised, spell, now );
                return 1;
            }
            default:
                return 0;
            }
        };
        const auto castSpellOn = [&]( const int32_t picked, const uint32_t now ) {
        CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
        CombatArmies::Figure & target = scene.armies.figures[static_cast<size_t>( picked )];
        const Game::Spells::Info & info = Game::Spells::info( castingSpell );
        int32_t power = 0;
        for ( const auto & [known, value] : caster.stack.spells )
            if ( known == castingSpell )
                power = value;
        if ( power == 0 ) // (a spell the hero was not given, headless casts, potions): the spell's power at the hero's level
            power = Game::Spells::power( castingSpell, std::max( caster.stack.level, 1 ), 100 );
        // FUN_00612290: a spell from an item is paid by the item - a potion leaves the backpack - else by the spell points.
        const auto potion = std::find_if( caster.stack.potions.begin(), caster.stack.potions.end(), [&]( const auto & p ) { return p.second == castingSpell; } );
        if ( castingPotion && potion != caster.stack.potions.end() ) {
            std::cout << "  drinks " << potion->first << std::endl;
            caster.stack.potionsDrunk.push_back( potion->first );
            caster.stack.potions.erase( potion );
        }
        else
            payForSpell( caster, castingSpell );
        castingPotion = false;
        bool resisted = false;
        const bool takes = CombatEffects::takesHold( caster, target, castingSpell, scene.blows, &resisted );
        std::cout << "  " << info.name << " on " << ( target.side == 0 ? "attacker" : "defender" ) << " slot " << target.slot << ( takes ? "" : ": resisted" ) << " (power " << power
                  << ", " << info.cost << " spell points, " << caster.stack.spellPoints << " left)" << std::endl;
        // S5 (COMBAT.md 28i): the spells with their own apply.
        const int32_t special = takes ? applySpecial( static_cast<size_t>( acting ), static_cast<size_t>( picked ), castingSpell, power, now ) : 0;
        if ( special == 2 )
            spellTick = true;
        // S5, FUN_00575BB0: a stack under Magic Mirror (magic_mirror, 0x4A) sends a hostile spell from an enemy back at its caster at half the power -
        // it still goes on the target (🟡 the bounce's own timing not traced: at once here; only the plain curses bounce so far, not the damage).
        if ( takes && special == 0 && info.curse && !info.damage && target.side != caster.side && CombatMelee::hasAbility( target, "magic_mirror" )
             && CombatTurns::alive( caster ) && CombatEffects::canAffect( caster, castingSpell ) ) {
            std::cout << "  Magic Mirror sends " << info.name << " back" << std::endl;
            CombatEffects::add( caster, putEffectOf( castingSpell ), caster.active, power / 2 );
            playSpell( acting, castingSpell, now );
        }
        if ( special != 0 ) {
        }
        else if ( takes && info.damage ) {
            // S3: the damage is the spell's power less the target's magic resistance (FUN_0040D000); it goes through the usual exchange (the number, the deaths).
            const int32_t damage = CombatEffects::spellDamage( target, &caster, power, castingSpell == 17 ? 69 : castingSpell );
            std::cout << "  " << damage << " damage" << std::endl;
            // S6: the spell's sound as it goes off (FUN_00612790 for a missile, FUN_0056B660 for the others); its art comes with the damage.
            CombatSounds::spell( castingSpell );
            if ( castingSpell == 17 ) {
                // S4b, t_chain_lightning (+0x1C FUN_005C8660, the hops FUN_005C7BF0): the first stack takes the power less its resistance as
                // Lightning's (FUN_0040D000(.., 0x45)); then the power halves and it leaps to the nearest stack - centre to centre - not struck yet
                // that Chain Lightning may go on, friend or foe (FUN_005C7EF0); five strikes at most, none once the power is below 1.
                // 🟡 A tie for the nearest is drawn at random in the original (FUN_00603690); here the first of them.
                std::vector<std::pair<size_t, int32_t>> strikes;
                if ( damage > 0 )
                    strikes.emplace_back( static_cast<size_t>( picked ), damage );
                std::vector<size_t> struck{ static_cast<size_t>( picked ) };
                int32_t hop = power;
                size_t last = static_cast<size_t>( picked );
                while ( struck.size() < 5 && ( hop /= 2 ) >= 1 ) {
                    const CombatArmies::Figure & from = scene.armies.figures[last];
                    int64_t best = -1;
                    size_t next = 0;
                    for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                        const CombatArmies::Figure & figure = scene.armies.figures[i];
                        if ( !CombatTurns::alive( figure ) || std::find( struck.begin(), struck.end(), i ) != struck.end()
                             || !spellTargetCheck( castingSpell, i, false ).first )
                            continue;
                        const int64_t dr = figure.row * 16 + figure.size * 8 - ( from.row * 16 + from.size * 8 );
                        const int64_t dc = figure.col * 16 + figure.size * 8 - ( from.col * 16 + from.size * 8 );
                        if ( best < 0 || dr * dr + dc * dc < best ) {
                            best = dr * dr + dc * dc;
                            next = i;
                        }
                    }
                    if ( best < 0 )
                        break;
                    struck.push_back( next );
                    last = next;
                    const int32_t leap = CombatEffects::spellDamage( scene.armies.figures[next], &caster, hop, 69 );
                    std::cout << "  leaps to " << ( scene.armies.figures[next].side == 0 ? "attacker" : "defender" ) << " slot " << scene.armies.figures[next].slot << ": "
                              << leap << " damage" << std::endl;
                    if ( leap > 0 )
                        strikes.emplace_back( next, leap );
                }
                if ( !strikes.empty() ) {
                    // S6: the bolt leaps from the caster to each in turn (missile.chain_lightning).
                    exchange = CombatMelee::Exchange::spellMissiles( scene.armies, strikes, castingSpell, scene.blows, now, "chain_lightning", acting, true );
                    numbersShown = 0;
                    spellAnimsShown = 0;
                    for ( const std::string & line : exchange.log() )
                        std::cout << "  " << line << std::endl;
                    exchangeLogged = exchange.log().size();
                    spellTick = true;
                }
            }
            else if ( damage > 0 ) {
                // S6, t_missile_spell (FUN_0061A750): Fire Bolt, Ice Bolt, Magic Arrow and Magic Fist fly from the caster; the damage lands on arrival.
                const char * missile = castingSpell == 0x27 ? "fire_bolt" : castingSpell == 0x3F ? "ice_bolt" : castingSpell == 0x47 ? "magic_arrow" : castingSpell == 0x48 ? "magic_fist" : nullptr;
                if ( missile != nullptr )
                    exchange = CombatMelee::Exchange::spellMissiles( scene.armies, { { static_cast<size_t>( picked ), damage } }, castingSpell, scene.blows, now, missile, acting, false );
                else
                    exchange = CombatMelee::Exchange( scene.armies, static_cast<size_t>( picked ), castingSpell, damage, scene.blows, now );
                numbersShown = 0;
                spellAnimsShown = 0;
                for ( const std::string & line : exchange.log() )
                    std::cout << "  " << line << std::endl;
                exchangeLogged = exchange.log().size();
                spellTick = true;
            }
        }
        else if ( takes ) {
            // COMBAT.md 17a, FUN_00575F70 -> FUN_00865580: Immortality (the Precognition potion) puts Guardian Angel on, with the cast's power,
            // and on the target's army member too (FUN_00619D10: member vtable +0xE4(0x35, 1)) - it stays after the battle. Luck puts Fortune
            // and Morale Mirth (putEffectOf).
            if ( castingSpell == 0x74 ) {
                const int32_t angelPower = power > 0 ? power : Game::Spells::power( 0x74, std::max( caster.stack.level, 1 ), 100 );
                CombatEffects::add( target, CombatEffects::GUARDIAN_ANGEL, target.active, angelPower );
                target.angelOnMember = 1;
                std::cout << "  Guardian Angel on the target, power " << angelPower << std::endl;
            }
            else
                CombatEffects::add( target, putEffectOf( castingSpell ), target.active, power );
            if ( std::getenv( "H4_COMBAT_SHOT" ) != nullptr )
                std::cout << "  now luck " << CombatTurns::luck( target ) << " morale " << CombatTurns::morale( target ) << std::endl;
            playSpell( picked, castingSpell, now ); // FUN_00575F70 -> FUN_00575960: the art and the sound
        }
        else if ( resisted )
            playSpell( picked, 0x4B, now ); // S6, FUN_00575DC0: resisted - Magic Resistance's art and sound over the target
        else
            CombatSounds::spell( castingSpell );
        std::string cast = Game::Town::stringsText( "combat_action.cast_spell" );
        for ( const char * token : { "%Spell", "%spell" } )
            cast = replaceAll( cast, token, info.name );
        postMessage( acting, "=" + cast, now );
        castThisTurn = true;
        castingSpell = -1;
        scene.reach = CombatTurns::Reach{};
        if ( !spellTick )
            endTurn( now );
        };
        // S5a (COMBAT.md 28g): the 22 summons of t_summoning_spell (the ids at 0x00995730: 155-157, 159-173, 175-177, 187; not Summon Ship 158).
        const auto summonSpell = []( const int32_t spell ) {
            return ( spell >= 155 && spell <= 177 && spell != 158 && spell != 174 ) || spell == 187;
        };
        // S5a: the hero casts the summon `castingSpell` at once, with no target (t_summoning_spell +0xC FUN_0087BDD0, +0x24 FUN_0087C1C0): the
        // count is the caster's power over the creature's experience value, at least 1 (FUN_0040CCD0 -> FUN_00865200). A living stack this spell
        // summoned before on the caster's side (FUN_00577FC0: the spell's effect on it, its creature) grows by the count - its starting count goes
        // up (FUN_005F9580) and count x hit points come back as FUN_005F38F0 resurrects, its wounds first; else a new stack joins the caster's
        // side (FUN_005EB4A0) with the spell's effect on it, placed by FUN_0087BAC0: of the places its footprint fits, those within 64 (4 cells)
        // of the nearest one to the caster's centre (FUN_00577170), then those whose 45-degree sector from the caster (FUN_0051EE00) is
        // closest to the caster's facing (+0x6C, not wrapping round), one drawn (FUN_00603690(new stack's id, caster's id, 0x10)). No place:
        // "summoning_no_room.spell" for a player's side, nothing spent, the spell dropped. Returns whether it was cast.
        const auto castSummon = [&]( const uint32_t now ) {
            const int32_t spell = castingSpell;
            castingSpell = -1;
            if ( acting < 0 )
                return false;
            const Game::Spells::Info & info = Game::Spells::info( spell );
            const Game::Town::CreatureInfo * creature = Game::Town::summonedCreature( spell );
            if ( creature == nullptr || creature->id < 0 )
                return false;
            const size_t casterIndex = static_cast<size_t>( acting );
            int32_t power = 0;
            for ( const auto & [known, value] : scene.armies.figures[casterIndex].stack.spells )
                if ( known == spell )
                    power = value;
            if ( power == 0 ) // (a spell the hero was not given, headless casts): the spell's power at the hero's level
                power = Game::Spells::power( spell, std::max( scene.armies.figures[casterIndex].stack.level, 1 ), 100 );
            const int32_t count = Game::Town::summonCount( spell, power );
            const int32_t side = scene.armies.figures[casterIndex].side;
            int32_t summoned = -1;
            for ( size_t i = 0; i < scene.armies.figures.size() && summoned < 0; ++i ) {
                const CombatArmies::Figure & other = scene.armies.figures[i];
                if ( other.side == side && !other.stack.hero && other.stack.creature == creature->id && other.hasEffect( spell ) && CombatTurns::alive( other ) )
                    summoned = static_cast<int32_t>( i );
            }
            std::string text;
            if ( summoned >= 0 ) {
                CombatArmies::Figure & stack = scene.armies.figures[static_cast<size_t>( summoned )];
                CombatMelee::Numbers numbers;
                const int32_t hp = CombatMelee::numbers( stack, numbers ) ? std::max( numbers.hitPoints, 1 ) : std::max( creature->hitPoints, 1 );
                stack.startCount += count;
                const int32_t room = std::max( 0, stack.startCount - stack.lostForGood - stack.stack.count );
                const int32_t heal = hp * count;
                const int32_t raised = std::clamp( ( hp - stack.wounds - 1 + heal ) / hp, 0, room );
                stack.wounds -= std::min( std::max( 0, heal - raised * hp ), stack.wounds );
                stack.stack.count += raised;
                text = " adds " + std::to_string( raised ) + " to the stack it summoned before (" + std::to_string( stack.stack.count ) + " now)";
            }
            else {
                CombatArmies::Figure figure;
                figure.side = side;
                figure.slot = -1; // not one of the army's slots: it leaves with the battle
                figure.stack.creature = creature->id;
                figure.stack.count = count;
                figure.stack.figure = AdvActor::creatureCombatResource( creature->id );
                figure.stack.speed = creature->speed;
                figure.stack.movement = creature->move * 100;
                if ( const AdvActor::Model * actor = figure.stack.figure.empty() ? nullptr : AdvActor::combatModel( figure.stack.figure ) ) {
                    figure.size = std::max( actor->combatSize, 1 );
                    figure.height = actor->combatHeight;
                }
                figure.stack.flying = CombatMelee::hasAbility( figure, "flying" );
                figure.stack.ranged = CombatMelee::hasAbility( figure, "ranged" );
                figure.stack.moraleImmune = CombatMelee::hasAbility( figure, "undead" ) || CombatMelee::hasAbility( figure, "mechanical" );
                figure.shots = figure.stack.ranged ? creature->shots : 0;
                // The side's hero's Tactics, Offense, Defense and Leadership reach it as they reach the side's other creatures (C11b).
                for ( const CombatArmies::Figure & other : scene.armies.figures )
                    if ( other.side == side && !other.stack.hero && other.slot >= 0 ) {
                        const Game::Town::CreatureInfo * own = Game::Town::creatureInfoById( other.stack.creature );
                        figure.stack.attackPercent = other.stack.attackPercent;
                        figure.stack.defensePercent = other.stack.defensePercent;
                        if ( own != nullptr ) {
                            figure.stack.speed += other.stack.speed - own->speed;
                            figure.stack.movement += other.stack.movement - own->move * 100;
                        }
                        break;
                    }
                figure.startCount = count;
                figure.facing = side == 0 ? AdvActor::NE : AdvActor::SW;
                figure.colour = scene.armies.figures[casterIndex].colour;
                int32_t lastId = 0;
                for ( const CombatArmies::Figure & other : scene.armies.figures )
                    lastId = std::max( lastId, other.id );
                figure.id = lastId + 1;
                CombatEffects::prepare( figure );
                figure.effects.push_back( { spell, 0, power } );
                // Where it can stand: put it in, then its footprint's places (FUN_00577170 with its own footprint).
                scene.armies.figures.push_back( figure );
                const size_t index = scene.armies.figures.size() - 1;
                scene.armies.figures[index].row = -100; // off the grid while its places are looked for
                scene.armies.figures[index].col = -100;
                const CombatTurns::Reach where = CombatTurns::search( scene.armies, index, scene.obstacleList );
                const CombatArmies::Figure & caster = scene.armies.figures[casterIndex];
                const int32_t cx = caster.row * 16 + caster.size * 8, cy = caster.col * 16 + caster.size * 8;
                const int32_t half = figure.size * 8;
                struct Spot
                {
                    int32_t row, col, distance;
                };
                std::vector<Spot> spots;
                const auto & rows = CombatObstacles::gridRows();
                for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r )
                    for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c ) {
                        const int32_t at = CombatTurns::cellIndex( r, c );
                        if ( at < 0 || !where.standable[static_cast<size_t>( at )] )
                            continue;
                        const double dx = r * 16 + half - cx, dy = c * 16 + half - cy;
                        spots.push_back( { r, c, static_cast<int32_t>( std::sqrt( dx * dx + dy * dy ) ) } );
                    }
                int32_t nearest = std::numeric_limits<int32_t>::max();
                for ( const Spot & spot : spots )
                    nearest = std::min( nearest, spot.distance );
                spots.erase( std::remove_if( spots.begin(), spots.end(), [nearest]( const Spot & spot ) { return spot.distance > nearest + 0x40; } ), spots.end() );
                // FUN_0051EE00's sector, and the caster's facing in the same numbering (the engine's facings run the other way round).
                const auto sector = []( const int32_t rows, const int32_t columns ) {
                    const int32_t degrees = static_cast<int32_t>( std::atan2( static_cast<double>( columns ), static_cast<double>( -rows ) ) * 180.0 / 3.14159265358979 );
                    return ( ( ( ( 360 - degrees ) % 360 ) * 2 + 45 ) / 90 ) & 7;
                };
                const int32_t facing = ( 8 - caster.facing ) % 8;
                int32_t closest = 7;
                for ( const Spot & spot : spots )
                    closest = std::min( closest, std::abs( sector( spot.row * 16 + half - cx, spot.col * 16 + half - cy ) - facing ) );
                spots.erase( std::remove_if( spots.begin(), spots.end(),
                                             [&]( const Spot & spot ) { return std::abs( sector( spot.row * 16 + half - cx, spot.col * 16 + half - cy ) - facing ) > closest; } ),
                             spots.end() );
                if ( spots.empty() ) {
                    scene.armies.figures.pop_back();
                    std::cout << "  " << info.name << ": no room" << std::endl;
                    if ( std::getenv( "H4_COMBAT_SHOT" ) == nullptr && !autoCombat && !scene.armies.sides[static_cast<size_t>( side )].computer )
                        Game::showInformationMessage( replaceAll( Game::Town::stringsText( "summoning_no_room.spell" ), "%creatures",
                                                                  Game::Town::summonedCreaturesText( spell, power ) ) );
                    return false;
                }
                scene.blows.addObject();
                const Spot & spot = spots[static_cast<size_t>( scene.blows( figure.id, caster.id, 0x10 ) ) % spots.size()];
                CombatArmies::Figure & placed = scene.armies.figures[index];
                placed.row = spot.row;
                placed.col = spot.col;
                summoned = static_cast<int32_t>( index );
                scene.fadeIn[summoned] = now; // S6: FUN_0087C1C0 -> FUN_005F4010, its appearance
                text = " summons " + std::to_string( count ) + " at " + std::to_string( spot.row ) + "," + std::to_string( spot.col );
            }
            CombatArmies::Figure & caster = scene.armies.figures[casterIndex];
            payForSpell( caster, spell );
            std::cout << "  " << info.name << " (power " << power << ", " << Game::Town::summonedCreaturesText( spell, power ) << ", " << info.cost << " spell points, "
                      << caster.stack.spellPoints << " left):" << text << std::endl;
            playSpell( summoned, spell, now );
            CombatSounds::spell( spell ); // S6: "sound.spell.summon <creature>" (the art, where there is one, plays it too)
            std::string cast = Game::Town::stringsText( "combat_action.cast_spell" );
            for ( const char * token : { "%Spell", "%spell" } )
                cast = replaceAll( cast, token, info.name );
            postMessage( acting, "=" + cast, now );
            castThisTurn = true;
            scene.reach = CombatTurns::Reach{};
            endTurn( now );
            return true;
        };
        // S4 (COMBAT.md 28d): the hero casts the army spell `castingSpell` at once (t_mass_spell +0xC FUN_0078CB00 / +0x24 FUN_0078CE60): every stack the
        // spell's own check allows (for a mass spell, its single spell's - FUN_005B3330 with the caster: immunities, the Friends / Enemies columns, the
        // alignment rules) gets the single spell's effect after its resist roll (FUN_00575F70), Holy Shout's Holy Word does its damage, Plague puts its
        // damage over time on without a roll (FUN_0078E320). No stack it can touch: "spell_no_effect.spells", nothing spent, the spell dropped.
        // Returns whether it was cast.
        const auto castArmySpell = [&]( const uint32_t now ) {
            const int32_t spell = castingSpell;
            castingSpell = -1;
            const int32_t single = massSingle( spell ) >= 0 ? massSingle( spell ) : spell;
            const Game::Spells::Info & info = Game::Spells::info( spell );
            // S4c, t_spell_sanctuary +0xC FUN_0078DC40 / FUN_0057C020: once a side has cast Sanctuary, not again for 9 rounds -
            // "sanctuary_in_timeout.spells".
            if ( spell == CombatEffects::SANCTUARY && acting >= 0 && round <= sanctuaryUntil[static_cast<size_t>( scene.armies.figures[static_cast<size_t>( acting )].side )] ) {
                std::cout << "  Sanctuary: not again until round " << sanctuaryUntil[static_cast<size_t>( scene.armies.figures[static_cast<size_t>( acting )].side )] + 1
                          << std::endl;
                if ( std::getenv( "H4_COMBAT_SHOT" ) == nullptr )
                    Game::showInformationMessage( replaceAll( replaceAll( Game::Town::stringsText( "sanctuary_in_timeout.spells" ), "%Spell_name", info.name ), "%spell_name", info.name ) );
                return false;
            }
            std::vector<size_t> targets;
            for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                if ( spellTargetCheck( single, i, false ).first && !( spell == CombatEffects::LIFE_DRAIN && static_cast<int32_t>( i ) == acting ) )
                    targets.push_back( i );
            if ( targets.empty() ) {
                std::cout << "  " << info.name << ": no stack it can touch" << std::endl;
                if ( std::getenv( "H4_COMBAT_SHOT" ) == nullptr )
                    Game::showInformationMessage( replaceAll( replaceAll( Game::Town::stringsText( "spell_no_effect.spells" ), "%Spell_name", info.name ), "%spell_name", info.name ) );
                return false;
            }
            CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
            int32_t power = 0;
            for ( const auto & [known, value] : caster.stack.spells )
                if ( known == spell )
                    power = value;
            if ( power == 0 ) // (a spell the hero was not given, headless casts): the spell's power at the hero's level
                power = Game::Spells::power( spell, std::max( caster.stack.level, 1 ), 100 );
            payForSpell( caster, spell );
            std::cout << "  " << info.name << " (power " << power << ", " << info.cost << " spell points, " << caster.stack.spellPoints << " left) on " << targets.size()
                      << " stacks" << std::endl;
            std::vector<std::pair<size_t, int32_t>> damages;
            std::vector<std::tuple<size_t, int32_t, bool>> heals; // S5: Mass Healing's and Divine Intervention's (figure, hit points, raise)
            int32_t drained = 0; // S4c: Life Drain's half of the damage
            for ( const size_t index : targets ) {
                CombatArmies::Figure & target = scene.armies.figures[index];
                const std::string where = std::string( target.side == 0 ? "attacker" : "defender" ) + " slot " + std::to_string( target.slot );
                if ( spell == CombatEffects::PLAGUE ) {
                    const int32_t damage = CombatEffects::spellDamage( target, &caster, power, spell );
                    CombatEffects::add( target, spell, target.active, damage );
                    std::cout << "    " << where << ": Plague, " << damage << " a turn" << std::endl;
                }
                else if ( spell == CombatEffects::LIFE_DRAIN ) {
                    // S4c, t_life_drain +0x1C FUN_0078EC60: the damage (no resist roll), half of what it takes kept for the caster.
                    const int32_t damage = CombatEffects::spellDamage( target, &caster, power, spell );
                    drained += std::min( damage, CombatMelee::totalHitPoints( target ) ) / 2;
                    std::cout << "    " << where << ": " << damage << " damage" << std::endl;
                    if ( damage > 0 )
                        damages.emplace_back( index, damage );
                }
                else if ( bool resisted = false; !CombatEffects::takesHold( caster, target, single, scene.blows, &resisted ) ) {
                    std::cout << "    " << where << ": resisted" << std::endl;
                    if ( resisted )
                        playSpell( static_cast<int32_t>( index ), 0x4B, now ); // S6, FUN_00575DC0
                    continue;
                }
                else if ( single == 0x38 || spell == 30 ) {
                    // S5: Mass Healing - Heal on each (FUN_0061C650); Divine Intervention (FUN_0078D5D0): every curse lifted, a creature's wounds healed by
                    // the power, a hero raised with it (FUN_005F38F0, a dead one stands).
                    if ( spell == 30 )
                        target.effects.erase( std::remove_if( target.effects.begin(), target.effects.end(),
                                                              []( const CombatArmies::Figure::SpellEffect & e ) { return Game::Spells::info( e.spell ).curse; } ),
                                              target.effects.end() );
                    else {
                        for ( const int32_t gone : { CombatEffects::POISON, CombatEffects::STUN, CombatEffects::PLAGUE } )
                            CombatEffects::remove( target, gone );
                        target.poison = 0;
                    }
                    if ( target.wounds > 0 || ( target.stack.hero && target.stack.count == 0 ) )
                        heals.emplace_back( index, power, spell == 30 && target.stack.hero );
                    std::cout << "    " << where << ": " << Game::Spells::info( single ).name << std::endl;
                    if ( heals.empty() || std::get<0>( heals.back() ) != index )
                        playSpell( static_cast<int32_t>( index ), single, now );
                    continue;
                }
                else if ( single == 0x23 || spell == 149 ) {
                    // S5: Mass Exorcism, Steal All Enchantments - the single's apply on each.
                    applySpecial( static_cast<size_t>( acting ), index, spell == 149 ? 0x95 : single, power, now );
                    continue;
                }
                else if ( Game::Spells::info( single ).damage ) {
                    const int32_t damage = CombatEffects::spellDamage( target, &caster, power, single );
                    std::cout << "    " << where << ": " << damage << " damage" << std::endl;
                    if ( damage > 0 )
                        damages.emplace_back( index, damage );
                }
                else {
                    CombatEffects::add( target, putEffectOf( single ), target.active, power );
                    std::cout << "    " << where << ": " << Game::Spells::info( single ).name << std::endl;
                }
                // S6: the art and sound over each stack it went on (FUN_00575960); a damaged one gets them with its damage.
                if ( damages.empty() || damages.back().first != index )
                    playSpell( static_cast<int32_t>( index ), single, now );
            }
            CombatSounds::spell( single );
            if ( spell == CombatEffects::LIFE_DRAIN && drained > 0 ) {
                // FUN_0078EF60, once the drain is back: the caster's wounds heal by it, the rest goes on as the spell's effect with that power (the
                // hit points it adds, +0x80; 🟡 the extra hit points are not counted yet), "+%d" over the caster.
                const int32_t healed = std::min( drained, caster.wounds );
                caster.wounds -= healed;
                if ( drained > healed )
                    CombatEffects::add( caster, CombatEffects::LIFE_DRAIN, caster.active, drained - healed );
                std::cout << "    the caster drains " << drained << " (" << healed << " of its wounds healed)" << std::endl;
            }
            if ( spell == CombatEffects::SANCTUARY ) {
                sanctuaryUntil[static_cast<size_t>( caster.side )] = round + 9;
                sanctuaryJustCast = true;
            }
            std::string cast = Game::Town::stringsText( "combat_action.cast_spell" );
            for ( const char * token : { "%Spell", "%spell" } )
                cast = replaceAll( cast, token, info.name );
            postMessage( acting, "=" + cast, now );
            castThisTurn = true;
            scene.reach = CombatTurns::Reach{};
            if ( !damages.empty() ) {
                if ( spell == 4 ) // S6: Armageddon's fire falls on each stack (missile.armageddon; 🟡 its timer FUN_00748EA0 and the fall not traced)
                    exchange = CombatMelee::Exchange::spellMissiles( scene.armies, damages, single, scene.blows, now, "armageddon", acting, false, true, true );
                else
                    exchange = CombatMelee::Exchange::spellDamages( scene.armies, damages, single, scene.blows, now, spell == CombatEffects::LIFE_DRAIN ); // S4b: at once
                numbersShown = 0;
                spellAnimsShown = 0;
                for ( const std::string & line : exchange.log() )
                    std::cout << "  " << line << std::endl;
                exchangeLogged = exchange.log().size();
                spellTick = true;
            }
            else if ( !heals.empty() ) {
                exchange = CombatMelee::Exchange::spellHeals( scene.armies, static_cast<size_t>( acting ), heals, single, scene.blows, now );
                numbersShown = 0;
                spellAnimsShown = 0;
                for ( const std::string & line : exchange.log() )
                    std::cout << "  " << line << std::endl;
                exchangeLogged = exchange.log().size();
                spellTick = true;
            }
            else
                endTurn( now );
            return true;
        };
        // S4b: the hero casts the area spell `castingSpell` at `aim` (t_fireball +0x24 FUN_00717470): the points spent, the blast's art at the point
        // (FUN_00717690 -> FUN_00718630 "spells.fireball"; t_inferno +0x4C FUN_00718880: at the centre and the four diagonals radius - 0x40 out), then
        // every stack taken gets the spell at once - the damage, the power less its magic resistance (+0x1C FUN_007183E0 -> FUN_0040D000, no resist
        // roll), or Cloud of Confusion's Confusion after its resist roll (FUN_00719900 -> FUN_00575F70(.., 0x15)). False when no enemy is taken.
        // 🟡 Magic Mirror bouncing it (ability 0x27 / spell 0x4A, FUN_00575BB0), the blast's timing against the reactions.
        const auto castBlastAt = [&]( const SpellAim & aim, const uint32_t now ) {
            const int32_t spell = castingSpell;
            if ( !aim.valid || !aim.enemy || acting < 0 )
                return false;
            castingSpell = -1;
            CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
            const Game::Spells::Info & info = Game::Spells::info( spell );
            int32_t power = 0;
            for ( const auto & [known, value] : caster.stack.spells )
                if ( known == spell )
                    power = value;
            if ( power == 0 )
                power = Game::Spells::power( spell, std::max( caster.stack.level, 1 ), 100 );
            payForSpell( caster, spell );
            std::cout << "  " << info.name << " at " << aim.x16 << "," << aim.y16 << " (power " << power << ", " << info.cost << " spell points, " << caster.stack.spellPoints
                      << " left) on " << aim.targets.size() << " stacks" << std::endl;
            std::vector<std::pair<size_t, int32_t>> damages;
            for ( const size_t index : aim.targets ) {
                CombatArmies::Figure & target = scene.armies.figures[index];
                const std::string where = std::string( target.side == 0 ? "attacker" : "defender" ) + " slot " + std::to_string( target.slot );
                if ( spell == 19 ) {
                    if ( CombatEffects::takesHold( caster, target, CombatEffects::CONFUSION, scene.blows ) ) {
                        CombatEffects::add( target, CombatEffects::CONFUSION, target.active, power );
                        playSpell( static_cast<int32_t>( index ), CombatEffects::CONFUSION, now ); // S6: with its sound
                        std::cout << "    " << where << ": Confusion" << std::endl;
                    }
                    else
                        std::cout << "    " << where << ": resisted" << std::endl;
                    continue;
                }
                const int32_t damage = CombatEffects::spellDamage( target, &caster, power, spell );
                std::cout << "    " << where << ": " << damage << " damage" << std::endl;
                if ( damage > 0 )
                    damages.emplace_back( index, damage );
            }
            std::vector<std::pair<int32_t, int32_t>> impacts;
            // S6: Fire Ring's own art round its centre (FUN_00714CD0: combat_actor "spells.fire ring"); the spell's sound (FUN_00612790).
            if ( spell == 43 || spell == 41 )
                impacts.emplace_back( aim.x16, aim.y16 );
            CombatSounds::spell( spell );
            if ( spell == 66 ) {
                const int32_t out = blastRadius( spell ) - 0x40;
                impacts = { { aim.x16, aim.y16 }, { aim.x16 - out, aim.y16 - out }, { aim.x16 - out, aim.y16 + out }, { aim.x16 + out, aim.y16 + out }, { aim.x16 + out, aim.y16 - out } };
            }
            std::string cast = Game::Town::stringsText( "combat_action.cast_spell" );
            for ( const char * token : { "%Spell", "%spell" } )
                cast = replaceAll( cast, token, info.name );
            postMessage( acting, "=" + cast, now );
            castThisTurn = true;
            scene.reach = CombatTurns::Reach{};
            for ( CombatArmies::Figure & figure : scene.armies.figures )
                figure.targeted = false;
            if ( !damages.empty() ) {
                exchange = CombatMelee::Exchange::spellDamages( scene.armies, damages, spell, scene.blows, now, true,
                                                                spell == 41 ? "combat_actor.spells.fire ring.h4d" : "combat_actor.spells.fireball.h4d", impacts );
                numbersShown = 0;
                spellAnimsShown = 0;
                for ( const std::string & line : exchange.log() )
                    std::cout << "  " << line << std::endl;
                exchangeLogged = exchange.log().size();
                spellTick = true;
            }
            else
                endTurn( now );
            return true;
        };
        // S4d: the caster, in its place, sprays Sparks the way of `angle` (t_spell_sparks +0x24 FUN_008670A0): it turns that way, the points are spent
        // and every stack the spray takes (FUN_00866160) gets the power less its magic resistance at once (FUN_00866C60's three sparks, FUN_00866710:
        // FUN_0040D000(.., power, 0x0E) each). 🟡 The three "spells.sparks" missiles (S6).
        const auto castSparks = [&]( const int32_t angle, const uint32_t now ) {
            if ( acting < 0 )
                return;
            castingSpell = -1;
            sparksAngle = -1;
            CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
            caster.facing = CombatMelee::facingOf( angle );
            const Game::Spells::Info & info = Game::Spells::info( 14 );
            int32_t power = 0;
            for ( const auto & [known, value] : caster.stack.spells )
                if ( known == 14 )
                    power = value;
            if ( power == 0 )
                power = Game::Spells::power( 14, std::max( caster.stack.level, 1 ), 100 );
            payForSpell( caster, 14 );
            const std::vector<size_t> victims = sparksVictims( caster.row, caster.col, angle );
            std::cout << "  Sparks from " << caster.row << "," << caster.col << " at " << angle << " degrees (power " << power << ", " << caster.stack.spellPoints
                      << " spell points left) on " << victims.size() << " stacks" << std::endl;
            std::vector<std::pair<size_t, int32_t>> damages;
            for ( const size_t index : victims ) {
                CombatArmies::Figure & target = scene.armies.figures[index];
                const int32_t damage = CombatEffects::spellDamage( target, &caster, power, 14 );
                std::cout << "    " << ( target.side == 0 ? "attacker" : "defender" ) << " slot " << target.slot << ": " << damage << " damage" << std::endl;
                if ( damage > 0 )
                    damages.emplace_back( index, damage );
            }
            std::string cast = Game::Town::stringsText( "combat_action.cast_spell" );
            for ( const char * token : { "%Spell", "%spell" } )
                cast = replaceAll( cast, token, info.name );
            postMessage( acting, "=" + cast, now );
            castThisTurn = true;
            scene.reach = CombatTurns::Reach{};
            for ( CombatArmies::Figure & figure : scene.armies.figures )
                figure.targeted = false;
            CombatSounds::spell( 14 );
            if ( !damages.empty() ) {
                // S6, FUN_00866C60: the sparks fly out (combat_actor "spells.sparks"; 🟡 one to each stack here, the original's three at facing - 1, facing,
                // facing + 1).
                exchange = CombatMelee::Exchange::spellMissiles( scene.armies, damages, 14, scene.blows, now, "spells.sparks", acting, false, true );
                numbersShown = 0;
                spellAnimsShown = 0;
                for ( const std::string & line : exchange.log() )
                    std::cout << "  " << line << std::endl;
                exchangeLogged = exchange.log().size();
                spellTick = true;
            }
            else
                endTurn( now );
        };
        // S6: the player's casts with the caster's cast_spell animation first (beginCast): Sparks the way it sprays, an area spell towards its point,
        // a single-target spell towards its stack.
        const auto startSparks = [&]( const int32_t angle, const uint32_t now ) {
            if ( acting >= 0 )
                scene.armies.figures[static_cast<size_t>( acting )].facing = CombatMelee::facingOf( angle );
            castingSpell = -1;
            sparksAngle = -1;
            beginCast( -1, -1, [&, angle]( const uint32_t t ) { castSparks( angle, t ); }, now );
        };
        const auto startBlast = [&]( const SpellAim & aim, const uint32_t now ) {
            if ( !aim.valid || !aim.enemy || acting < 0 )
                return false;
            const int32_t spell = castingSpell;
            castingSpell = -1;
            for ( CombatArmies::Figure & figure : scene.armies.figures )
                figure.targeted = false;
            beginCast( aim.x16, aim.y16, [&, spell, aim]( const uint32_t t ) {
                castingSpell = spell;
                castBlastAt( aim, t );
            }, now );
            return true;
        };
        const auto startSpellOn = [&]( const int32_t picked, const uint32_t now ) {
            const int32_t spell = castingSpell;
            const CombatArmies::Figure & target = scene.armies.figures[static_cast<size_t>( picked )];
            castingSpell = -1;
            beginCast( target.positionX() + target.size * 8, target.positionY() + target.size * 8, [&, spell, picked]( const uint32_t t ) {
                castingSpell = spell;
                castSpellOn( picked, t );
            }, now );
        };
        // S5 (COMBAT.md 28i): Teleport (t_teleport_spell, 178), Displacement (t_spell_displacement, 28) and Sacrifice (t_sacrifice, 136) take a second pick after
        // their stack - where it goes, or who gets the sacrificed's life. `spellStage` 1 while the second is asked for; `stageReach` the target's places.
        int32_t spellStage = 0;
        int32_t stageTarget = -1;
        CombatTurns::Reach stageReach;
        // Headless (H4_COMBAT_CAST with H4_COMBAT_PUT): the picks given instead of the mouse's.
        int32_t stageForceStack = -1;
        CombatTurns::Cell stageForceCell{ -1, -1 };
        const auto stagedSpell = []( const int32_t spell ) { return spell == 178 || spell == 28 || spell == 136 || spell == 0x4F; }; // S5: Martyr too
        // The anchor the stage target would go to for the mouse (-1 when it cannot): Teleport the place under the mouse (FUN_0087ED30); Displacement its
        // own size in cells the way of the mouse - one of eight (FUN_008604E0: the direction x the size x 8 in 1/16 cells), if it fits.
        const auto stageDestination = [&]( const engine4heroes::Point & mouse ) -> CombatTurns::Cell {
            if ( stageTarget < 0 || !( layout.battlefield & mouse ) || ( castingSpell != 178 && castingSpell != 28 ) )
                return { -1, -1 };
            const CombatArmies::Figure & target = scene.armies.figures[static_cast<size_t>( stageTarget )];
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            const int32_t fx = static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ), fy = static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY );
            CombatTurns::Cell anchor{ -1, -1 };
            if ( stageForceCell.first >= 0 )
                anchor = stageForceCell;
            else if ( castingSpell == 178 ) {
                const CombatTurns::Cell cell = CombatTurns::cellAt( scene.field, fx, fy );
                if ( cell.first < 0 )
                    return { -1, -1 };
                anchor = { cell.first - ( target.size - 1 ) / 2, cell.second - ( target.size - 1 ) / 2 };
            }
            else {
                const CombatTurns::Cell point = CombatTurns::pointAt( scene.field, fx, fy );
                if ( point.first < 0 )
                    return { -1, -1 };
                const int32_t angle = CombatMelee::angleOf( point.first - ( target.row * 16 + target.size * 8 ), point.second - ( target.col * 16 + target.size * 8 ) );
                int32_t best = 1000, dr = 0, dc = 0;
                for ( int32_t r = -1; r <= 1; ++r )
                    for ( int32_t c = -1; c <= 1; ++c ) {
                        if ( r == 0 && c == 0 )
                            continue;
                        const int32_t gap = std::abs( ( ( CombatMelee::angleOf( r, c ) - angle ) % 360 + 540 ) % 360 - 180 );
                        if ( gap < best ) {
                            best = gap;
                            dr = r;
                            dc = c;
                        }
                    }
                anchor = { target.row + dr * target.size, target.col + dc * target.size };
            }
            const int32_t at = CombatTurns::cellIndex( anchor.first, anchor.second );
            if ( at < 0 || stageReach.figure != stageTarget || !stageReach.standable[static_cast<size_t>( at )] || ( anchor.first == target.row && anchor.second == target.col ) )
                return { -1, -1 };
            return anchor;
        };
        // The second pick's click. Returns whether the spell went off (or its first pick was taken).
        const auto stageClick = [&]( const engine4heroes::Point & mouse, const uint32_t now ) {
            if ( acting < 0 )
                return false;
            const int32_t spell = castingSpell;
            if ( spellStage == 0 ) {
                const int32_t picked = stageForceStack >= 0 ? stageForceStack : stackAt( mouse );
                if ( picked < 0 || !spellTargetValid( spell, static_cast<size_t>( picked ) ) )
                    return false;
                stageTarget = picked;
                spellStage = 1;
                stageReach = CombatTurns::Reach{};
                if ( spell != 136 && spell != 0x4F ) {
                    // Its places (the target's footprint off the grid meanwhile, as castSummon's search).
                    CombatArmies::Figure & target = scene.armies.figures[static_cast<size_t>( picked )];
                    const int32_t row = target.row, col = target.col;
                    target.row = target.col = -100;
                    stageReach = CombatTurns::search( scene.armies, static_cast<size_t>( picked ), scene.obstacleList );
                    stageReach.figure = picked;
                    target.row = row;
                    target.col = col;
                }
                std::cout << "  " << Game::Spells::info( spell ).name << ": " << ( spell == 136 ? "who gets the life?" : "where to?" ) << std::endl;
                return true;
            }
            const int32_t first = stageTarget;
            CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
            CombatArmies::Figure & target = scene.armies.figures[static_cast<size_t>( first )];
            if ( spell == 0x4F ) {
                // Martyr (t_spell_martyr, its own aim +0x38 / +0x40): the first friend becomes the martyr (0x4F), the second its client (martyr_client 0xC1,
                // FUN_0078B620) whose damage the martyr takes for the rest of the battle.
                const int32_t second = stageForceCell.first >= 0 ? stageForceCell.first : stackAt( mouse );
                if ( second < 0 || second == first || !CombatTurns::alive( scene.armies.figures[static_cast<size_t>( second )] )
                     || scene.armies.figures[static_cast<size_t>( second )].side != caster.side )
                    return false;
                castingSpell = -1;
                spellStage = 0;
                const CombatArmies::Figure & client = scene.armies.figures[static_cast<size_t>( second )];
                beginCast( client.positionX() + client.size * 8, client.positionY() + client.size * 8, [&, spell, first, second]( const uint32_t t ) {
                    CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                    CombatArmies::Figure & martyr = scene.armies.figures[static_cast<size_t>( first )];
                    CombatArmies::Figure & protectedOne = scene.armies.figures[static_cast<size_t>( second )];
                    payForSpell( self, spell );
                    CombatEffects::add( martyr, 0x4F, martyr.active, 0 );
                    CombatEffects::add( protectedOne, 0xC1, protectedOne.active, martyr.id );
                    playSpell( first, 0x4F, t );
                    playSpell( second, 0xC1, t );
                    std::cout << "  Martyr: slot " << martyr.slot << " takes the damage of slot " << protectedOne.slot << std::endl;
                    std::string cast = Game::Town::stringsText( "combat_action.cast_spell" );
                    for ( const char * token : { "%Spell", "%spell" } )
                        cast = replaceAll( cast, token, Game::Spells::info( spell ).name );
                    postMessage( acting, "=" + cast, t );
                    castThisTurn = true;
                    scene.reach = CombatTurns::Reach{};
                    endTurn( t );
                }, now );
                return true;
            }
            if ( spell == 136 ) {
                // Sacrifice (t_sacrifice +0x20 FUN_00808130): the first stack is destroyed, the second friendly one gets twice its hit points back (the
                // wounds, then the dead, FUN_005F38F0).
                const int32_t second = stageForceCell.first >= 0 ? stageForceCell.first : stackAt( mouse );
                if ( second < 0 || second == first || !CombatTurns::alive( scene.armies.figures[static_cast<size_t>( second )] )
                     || scene.armies.figures[static_cast<size_t>( second )].side != caster.side || scene.armies.figures[static_cast<size_t>( second )].stack.hero )
                    return false;
                castingSpell = -1;
                spellStage = 0;
                const CombatArmies::Figure & recipient = scene.armies.figures[static_cast<size_t>( second )];
                beginCast( recipient.positionX() + recipient.size * 8, recipient.positionY() + recipient.size * 8, [&, spell, first, second]( const uint32_t t ) {
                    CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                    CombatArmies::Figure & victim = scene.armies.figures[static_cast<size_t>( first )];
                    payForSpell( self, spell );
                    const int32_t life = CombatMelee::totalHitPoints( victim ) * 2;
                    std::cout << "  Sacrifice: slot " << victim.slot << " destroyed, " << life << " hit points to slot " << scene.armies.figures[static_cast<size_t>( second )].slot << std::endl;
                    victim.lostForGood += victim.stack.count;
                    victim.stack.count = 0;
                    victim.wounds = 0;
                    victim.action = "die"; // it lies on its last frame
                    if ( const AdvObject::Model * dying = CombatArmies::poseModel( victim ) )
                        victim.frame = std::max( 0, dying->frameCount() - 1 );
                    playSpell( first, spell, t );
                    {
                        std::string cast = Game::Town::stringsText( "combat_action.cast_spell" );
                        for ( const char * token : { "%Spell", "%spell" } )
                            cast = replaceAll( cast, token, Game::Spells::info( spell ).name );
                        postMessage( acting, "=" + cast, t );
                    }
                    exchange = CombatMelee::Exchange::spellHeal( scene.armies, static_cast<size_t>( acting ), static_cast<size_t>( second ), spell, life, true, scene.blows, t );
                    numbersShown = 0;
                    spellAnimsShown = 0;
                    for ( const std::string & line : exchange.log() )
                        std::cout << "  " << line << std::endl;
                    exchangeLogged = exchange.log().size();
                    spellTick = true;
                    castThisTurn = true;
                    scene.reach = CombatTurns::Reach{};
                }, now );
                return true;
            }
            const CombatTurns::Cell to = stageDestination( mouse );
            if ( to.first < 0 )
                return false;
            castingSpell = -1;
            spellStage = 0;
            beginCast( target.positionX() + target.size * 8, target.positionY() + target.size * 8, [&, spell, first, to]( const uint32_t t ) {
                CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                CombatArmies::Figure & moved = scene.armies.figures[static_cast<size_t>( first )];
                payForSpell( self, spell );
                // FUN_0087E840 / FUN_008604E0 first roll the resist (FUN_00575DC0); resisted, Magic Resistance's art and nothing moves.
                bool resisted = false;
                if ( !CombatEffects::takesHold( self, moved, spell, scene.blows, &resisted ) ) {
                    playSpell( first, resisted ? 0x4B : spell, t );
                    std::cout << "  " << Game::Spells::info( spell ).name << " resisted" << std::endl;
                }
                else {
                    playSpell( first, spell, t );
                    CombatSounds::spell( spell );
                    std::cout << "  " << Game::Spells::info( spell ).name << ": slot " << moved.slot << " from " << moved.row << "," << moved.col << " to " << to.first << ","
                              << to.second << std::endl;
                    moved.row = to.first;
                    moved.col = to.second;
                    moved.x16 = moved.y16 = -1;
                    moved.raised = false;
                    moved.raise = 0;
                    CombatSiege::settle( moved ); // C16d: on or off a tower where it lands
                    scene.fadeIn[first] = t; // 🟡 the original's own teleport / displacement art (spells.displacement) not played
                }
                std::string cast = Game::Town::stringsText( "combat_action.cast_spell" );
                for ( const char * token : { "%Spell", "%spell" } )
                    cast = replaceAll( cast, token, Game::Spells::info( spell ).name );
                postMessage( acting, "=" + cast, t );
                castThisTurn = true;
                scene.reach = CombatTurns::Reach{};
                endTurn( t );
            }, now );
            return true;
        };
        // S4e (COMBAT.md 28k): Quicksand (t_quicksand_spell, 0x7B) and Smoke (t_summon_smoke, 0x8E), aimed at a cell. Quicksand lays patches of its art's
        // footprint (combat_actor "spells.quicksand", FUN_007F1670) from the cell outwards until they cover the power in cells (FUN_007F27F0 counts the cells
        // its patches add against FUN_0040CCD0's power; 🟡 the original lays them along the mouse's drag from a first click, here round the cell); Smoke
        // puts its cloud (combat_actor "spells.smoke", FUN_0087AF10) on the cell for the rest of the battle (🟡 its duration not traced).
        std::vector<bool> quicksandCells;
        std::vector<std::pair<int32_t, int32_t>> smokeCentres;
        const auto rawCell = [&]( const engine4heroes::Point & mouse ) -> CombatTurns::Cell {
            if ( !( layout.battlefield & mouse ) )
                return { -1, -1 };
            const double scaleX = static_cast<double>( Battlefield::fieldWidth ) / std::max( ground.width(), 1 );
            const double scaleY = static_cast<double>( Battlefield::fieldHeight ) / std::max( ground.height(), 1 );
            return CombatTurns::cellAt( scene.field, static_cast<int32_t>( ( mouse.x - layout.battlefield.x ) * scaleX ),
                                        static_cast<int32_t>( ( mouse.y - layout.battlefield.y ) * scaleY ) );
        };
        const auto castPatch = [&]( const int32_t spell, const CombatTurns::Cell cell, const uint32_t now ) {
            if ( acting < 0 || cell.first < 0 || CombatObstacles::edgeCell( cell.first, cell.second ) )
                return false;
            castingSpell = -1;
            beginCast( cell.first * 16 + 8, cell.second * 16 + 8, [&, spell, cell]( const uint32_t t ) {
                CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                int32_t power = 0;
                for ( const auto & [known, value] : self.stack.spells )
                    if ( known == spell )
                        power = value;
                if ( power == 0 )
                    power = Game::Spells::power( spell, std::max( self.stack.level, 1 ), 100 );
                payForSpell( self, spell );
                CombatSounds::spell( spell );
                if ( spell == 0x7B ) {
                    const std::string resource = "combat_actor.spells.quicksand.h4d";
                    const AdvActor::Model * actor = AdvActor::combatModel( resource );
                    const int32_t size = actor != nullptr ? std::max( actor->combatSize, 1 ) : 2;
                    std::vector<std::pair<int32_t, int32_t>> order;
                    const auto & rows = CombatObstacles::gridRows();
                    int32_t last = 0;
                    for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r )
                        for ( int32_t c = rows[static_cast<size_t>( r )].first; c < rows[static_cast<size_t>( r )].second; ++c ) {
                            order.emplace_back( r, c );
                            last = std::max( last, CombatTurns::cellIndex( r, c ) );
                        }
                    if ( quicksandCells.size() < static_cast<size_t>( last + 1 ) )
                        quicksandCells.resize( static_cast<size_t>( last + 1 ), false );
                    std::sort( order.begin(), order.end(), [&cell]( const auto & a, const auto & b ) {
                        const int32_t da = ( a.first - cell.first ) * ( a.first - cell.first ) + ( a.second - cell.second ) * ( a.second - cell.second );
                        const int32_t db = ( b.first - cell.first ) * ( b.first - cell.first ) + ( b.second - cell.second ) * ( b.second - cell.second );
                        return da < db;
                    } );
                    int32_t covered = 0, patches = 0;
                    for ( const auto & [r, c] : order ) {
                        if ( covered >= power )
                            break;
                        const int32_t at = CombatTurns::cellIndex( r, c );
                        if ( at < 0 || quicksandCells[static_cast<size_t>( at )] )
                            continue;
                        bool fits = true;
                        for ( int32_t i = 0; i < size && fits; ++i )
                            for ( int32_t j = 0; j < size && fits; ++j )
                                fits = CombatObstacles::insideGrid( r + i, c + j ) && !CombatObstacles::edgeCell( r + i, c + j )
                                       && !quicksandCells[static_cast<size_t>( CombatTurns::cellIndex( r + i, c + j ) )];
                        if ( !fits )
                            continue;
                        for ( int32_t i = 0; i < size; ++i )
                            for ( int32_t j = 0; j < size; ++j )
                                quicksandCells[static_cast<size_t>( CombatTurns::cellIndex( r + i, c + j ) )] = true;
                        covered += size * size;
                        ++patches;
                        scene.spellObjects.push_back( { resource, r, c, size, true } );
                    }
                    CombatTurns::setQuicksand( quicksandCells );
                    std::cout << "  Quicksand at " << cell.first << "," << cell.second << ": " << patches << " patches, " << covered << " cells (power " << power << ")"
                              << std::endl;
                }
                else {
                    smokeCentres.push_back( cell );
                    CombatMelee::setSmokeClouds( smokeCentres );
                    scene.spellObjects.push_back( { "combat_actor.spells.smoke.h4d", cell.first - 1, cell.second - 1, 3, false } );
                    std::cout << "  Smoke at " << cell.first << "," << cell.second << std::endl;
                }
                std::string cast = Game::Town::stringsText( "combat_action.cast_spell" );
                for ( const char * token : { "%Spell", "%spell" } )
                    cast = replaceAll( cast, token, Game::Spells::info( spell ).name );
                postMessage( acting, "=" + cast, t );
                castThisTurn = true;
                scene.reach = CombatTurns::Reach{};
                endTurn( t );
            }, now );
            return true;
        };
        // S8 (COMBAT.md 28j): the acting computer stack's spell candidates for CombatAi::choose - every spell it may cast now (castable, its points) at each
        // place it may go, with what it does to each stack in hit points: damage (FUN_0040D000, the power less the resistance), a blessing's or curse's worth
        // as the quick-combat simulator prices it (COMBAT.md 31g, FUN_00848090: H x Value x 0.005 a blessing, (H - 100 H / (Value + 100)) / 2 a curse, for each
        // of Offense and Defense; x the chance a resisted spell takes), a heal (the wounds it cures), Resurrection (the hit points back), Hand of Death and
        // Banish (whole creatures), a summon (its creatures' hit points). 🟡 The spell actions' own value functions (+0x2C) are not traced; Teleport,
        // Displacement, Sacrifice, the raising spells, the copies, Sparks and Steal Enchantment are not offered.
        spellCandidates = [&]() {
            std::vector<CombatAi::SpellCandidate> result;
            if ( acting < 0 )
                return result;
            CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
            if ( !caster.stack.hero && !creatureCaster( caster ) )
                return result;
            refreshCreatureSpells( caster );
            const int32_t points = caster.stack.hero ? caster.stack.spellPoints : caster.spellPoints;
            const auto worthOf = [&]( const int32_t spell, const size_t index, const bool friendly ) -> int32_t {
                const Game::Spells::Info & info = Game::Spells::info( spell );
                const CombatArmies::Figure & target = scene.armies.figures[index];
                if ( info.aiValue <= 0 || target.hasEffect( putEffectOf( spell ) ) )
                    return 0;
                const int32_t h = CombatMelee::totalHitPoints( target );
                int32_t w = 0;
                if ( info.blessing && friendly )
                    w = static_cast<int32_t>( h * info.aiValue * 0.005 );
                else if ( info.curse && !friendly )
                    w = ( h + static_cast<int32_t>( -100.0 * h / ( info.aiValue + 100 ) ) ) / 2;
                const int32_t terms = ( info.aiOffense ? 1 : 0 ) + ( info.aiDefense ? 1 : 0 );
                w *= std::max( terms, 1 );
                if ( !friendly && ( info.resisted || info.resistedIfEnemy ) )
                    w = w * ( 100 - CombatEffects::magicResistance( target, spell ) ) / 100;
                return std::max( w, 0 );
            };
            // What the spell does to one stack: (hit points, +1 good for the caster's side / -2 bad), or {0, 0}.
            const auto effectOn = [&]( const int32_t spell, const int32_t power, const size_t index ) -> std::pair<int32_t, int32_t> {
                const Game::Spells::Info & info = Game::Spells::info( spell );
                const CombatArmies::Figure & target = scene.armies.figures[index];
                const bool friendly = target.side == caster.side;
                CombatMelee::Numbers numbers;
                const int32_t hp = !target.stack.hero && CombatMelee::numbers( target, numbers ) ? std::max( numbers.hitPoints, 1 ) : 1;
                switch ( spell ) {
                case 0x38:
                case 0x8B:
                case 8:
                    return friendly ? std::make_pair( std::min( power, target.wounds ) + ( target.hasEffect( CombatEffects::POISON ) ? target.poison * 2 : 0 ), 1 ) : std::make_pair( 0, 0 );
                case 0x85:
                    return friendly ? std::make_pair( std::min( power, target.wounds + hp * std::max( 0, target.startCount - target.lostForGood - target.stack.count ) ), 1 )
                                    : std::make_pair( 0, 0 );
                case 0x36:
                    return friendly ? std::make_pair( 0, 0 ) : std::make_pair( std::min( std::max( power, 1 ), target.stack.count ) * hp, 1 );
                case 5:
                    return friendly ? std::make_pair( 0, 0 ) : std::make_pair( CombatEffects::spellDamage( target, &caster, power, 5 ) / hp * hp, 1 );
                case CombatEffects::POISON:
                    return friendly || target.hasEffect( CombatEffects::POISON ) ? std::make_pair( 0, 0 )
                                                                                 : std::make_pair( CombatEffects::spellDamage( target, &caster, power, spell ) * 2, 1 );
                default:
                    break;
                }
                if ( info.damage ) {
                    const int32_t damage = std::min( CombatEffects::spellDamage( target, &caster, power, spell == 17 ? 69 : spell ), CombatMelee::totalHitPoints( target ) );
                    return { damage, friendly ? -2 : 1 };
                }
                const int32_t w = worthOf( spell, index, friendly );
                return { w, w > 0 ? 1 : 0 };
            };
            static const std::set<int32_t> skipped{ 14, 178, 28, 136, 2, 0x18, 0x7C, 0x7D, 0x7E, 0x12, 0x40, 0x95, 0x96, 0x81, 0x4F, 0x7B, 0x8E };
            for ( const auto & [spell, known] : caster.stack.spells ) {
                const int32_t power = known > 0 ? known : Game::Spells::power( spell, std::max( caster.stack.level, 1 ), 100 );
                if ( !castableSpell( spell ) || skipped.count( spell ) > 0 || combatCost( caster, spell ) > points )
                    continue;
                if ( summonSpell( spell ) ) {
                    const Game::Town::CreatureInfo * creature = Game::Town::summonedCreature( spell );
                    CombatAi::SpellCandidate candidate;
                    candidate.spell = spell;
                    candidate.kind = 2;
                    candidate.flat = creature != nullptr ? Game::Town::summonCount( spell, power ) * creature->hitPoints : 0;
                    result.push_back( candidate );
                    continue;
                }
                if ( armySpell( spell ) ) {
                    const int32_t single = massSingle( spell ) >= 0 ? massSingle( spell ) : spell;
                    CombatAi::SpellCandidate candidate;
                    candidate.spell = spell;
                    candidate.kind = 2;
                    for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                        if ( spellTargetCheck( single, i, false ).first && !( spell == CombatEffects::LIFE_DRAIN && static_cast<int32_t>( i ) == acting ) ) {
                            const auto [hitPoints, sign] = effectOn( single, power, i );
                            if ( sign != 0 && hitPoints > 0 )
                                candidate.effects.emplace_back( i, hitPoints, sign );
                        }
                    if ( !candidate.effects.empty() )
                        result.push_back( candidate );
                    continue;
                }
                if ( aimsAtPoint( spell ) ) {
                    // At each enemy's centre cell (🟡 the original tries every cell).
                    for ( size_t e = 0; e < scene.armies.figures.size(); ++e ) {
                        const CombatArmies::Figure & enemy = scene.armies.figures[e];
                        if ( enemy.side == caster.side || !CombatTurns::alive( enemy ) )
                            continue;
                        const int32_t row = enemy.row + enemy.size / 2, col = enemy.col + enemy.size / 2;
                        const SpellAim aim = spellAimAt( spell, row, col, spell == 41 ? -1 : static_cast<int32_t>( e ) );
                        if ( !aim.valid || !aim.enemy || aim.unseen )
                            continue;
                        CombatAi::SpellCandidate candidate;
                        candidate.spell = spell;
                        candidate.kind = 1;
                        candidate.x16 = row;
                        candidate.y16 = col;
                        candidate.target = static_cast<int32_t>( e );
                        for ( const size_t t : aim.targets ) {
                            const auto [hitPoints, sign] = spell == 19 ? effectOn( CombatEffects::CONFUSION, power, t ) : effectOn( spell, power, t );
                            if ( sign != 0 && hitPoints > 0 )
                                candidate.effects.emplace_back( t, hitPoints, spell == 19 && scene.armies.figures[t].side == caster.side ? -2 : sign );
                        }
                        if ( !candidate.effects.empty() )
                            result.push_back( candidate );
                    }
                    continue;
                }
                for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                    if ( !spellTargetCheck( spell, i ).first )
                        continue;
                    const auto [hitPoints, sign] = effectOn( spell, power, i );
                    if ( sign <= 0 || hitPoints <= 0 )
                        continue;
                    CombatAi::SpellCandidate candidate;
                    candidate.spell = spell;
                    candidate.kind = 0;
                    candidate.target = static_cast<int32_t>( i );
                    candidate.effects.emplace_back( i, spell == 17 ? hitPoints * 3 / 2 : hitPoints, sign ); // 🟡 Chain Lightning's leaps as half again
                    result.push_back( candidate );
                }
            }
            return result;
        };
        castCandidate = [&]( const CombatAi::SpellCandidate & candidate, const uint32_t now ) {
            const int32_t spell = candidate.spell;
            castingSpell = spell;
            castingPotion = false;
            castingCharges = -1;
            if ( candidate.kind == 0 ) {
                startSpellOn( candidate.target, now );
                return;
            }
            if ( candidate.kind == 1 ) {
                const SpellAim aim = spellAimAt( spell, candidate.x16, candidate.y16, spell == 41 ? -1 : candidate.target );
                if ( !startBlast( aim, now ) ) {
                    castingSpell = -1;
                    endTurn( now );
                }
                return;
            }
            castingSpell = -1;
            beginCast( -1, -1, [&, spell]( const uint32_t t ) {
                castingSpell = spell;
                const bool cast = summonSpell( spell ) ? castSummon( t ) : castArmySpell( t );
                if ( !cast ) {
                    castingSpell = -1;
                    if ( acting >= 0 )
                        scene.armies.figures[static_cast<size_t>( acting )].defending = true;
                    endTurn( t );
                }
            }, now );
        };
        // The computer's rule plays every stack turn at once (animations skipped, the clock only counts) until the battle is over or `turns` ran out (C14b, and the
        // headless H4_COMBAT_AIRUN). Returns the clock's last value.
        const auto simulate = [&]( const int32_t turns ) {
            uint32_t t = 100000;
            // S6: the instant turns make no sound.
            const bool wasMuted = CombatSounds::muted();
            CombatSounds::setMuted( true );
            simulating = true;
            struct Unmute
            {
                bool to;
                bool & flag;
                ~Unmute()
                {
                    CombatSounds::setMuted( to );
                    flag = false;
                }
            } unmute{ wasMuted, simulating };
            for ( int32_t turn = 0; turn < turns && acting >= 0 && endAt == 0; ++turn ) {
                autoTurn( t );
                for ( int32_t guard = 0; guard < 2000 && ( walk.active() || exchange.active() ); ++guard ) {
                    if ( walk.active() ) {
                        if ( !walk.update( scene.armies, t ) ) {
                            walk = CombatTurns::Walk{};
                            if ( attackTarget >= 0 )
                                startExchange( attackTarget, t );
                            else
                                endTurn( t );
                        }
                    }
                    else {
                        while ( exchange.update( scene.armies, t ) )
                            t += 20;
                        finishExchange( t );
                    }
                    t += 20;
                }
            }
            return t;
        };
        // D6 (COMBAT.md 31): heroes4.exe's Quick Combat is not fought - the simulator on a line (FUN_008462F0 / FUN_00848660) settles it,
        // with a neutral side's 1.0 .. 1.5 by the difficulty; the results window, then the losses as after a battle.
        // H4_COMBAT_QUICK_STANDIN=1 keeps the old stand-in (the battle fought out by the computer's rule) for comparison.
        if ( quick && std::getenv( "H4_COMBAT_QUICK_STANDIN" ) == nullptr ) {
            const CombatSim::Result sim = CombatSim::run( setup, scene.seed, CombatAi::difficulty() );
            showCombatResults( sim.armies, sim.winner );
            const CombatOutcome outcome = sim.winner < 0 ? CombatOutcome::BOTH_DIED : sim.winner == 0 ? CombatOutcome::WON : CombatOutcome::LOST;
            if ( report != nullptr ) {
                *report = CombatReport{};
                report->outcome = outcome;
                report->town = scene.armies.sides[0].retreatTown;
                for ( const CombatArmies::Figure & figure : sim.armies.figures ) {
                    if ( figure.slot < 0 || figure.slot >= 7 )
                        continue;
                    const size_t side = static_cast<size_t>( figure.side ), slot = static_cast<size_t>( figure.slot );
                    report->left[side][slot] = std::max( 0, figure.stack.count );
                    report->creature[side][slot] = figure.stack.hero ? -1 : figure.stack.creature;
                    report->lost[side][slot] = std::max( 0, figure.startCount - figure.stack.count );
                    report->wounds[side][slot] = std::max( 0, figure.wounds );
                }
            }
            return outcome;
        }
        if ( quick ) {
            // Quick Combat: no screen - the battle is fought out and the results dialog shown (the original's quick combat resolves "immediately and without going to the
            // Combat Screen").
            simulate( 5000 );
            std::cout << "Quick combat: " << ( endAt == 0 ? "no end after 5000 turns" : endWinner < 0 ? "everyone died" : endWinner == 0 ? "the attacker won" : "the defender won" )
                      << std::endl;
            if ( endAt == 0 )
                return finish( CombatOutcome::LEFT );
            showCombatResults( scene.armies, endWinner );
            return finish( endWinner < 0 ? CombatOutcome::BOTH_DIED : endWinner == 0 ? CombatOutcome::WON : CombatOutcome::LOST );
        }
        // The cursor: walk, fly or teleport over a reachable place (layers.cursor.combat.walk / fly / teleport, four frames
        // round their hot spot), else the arrow.
        // COMBAT.md 10h, FUN_00571A50 (the battlefield's mouse-over): the mouse coming onto another stack (+0x378) that loops its
        // wait and is not Frozen makes it play its fidget once (FUN_005ED7B0(3)) - creatures and heroes alike; the stacks the
        // pointed action would hit are "targeted" (+0xB75, FUN_00576BD0): target_shadow under them, what stands in front of
        // them drawn see-through. Outside the player's choice the stack under the mouse is the one targeted (and the cursor is
        // the "?" info one).
        // Plays a stack's fidget once if it loops its wait, is not Frozen and has the art (FUN_005ED7B0(3)).
        const auto startFidget = [&]( CombatArmies::Figure & figure, const uint32_t now ) -> bool {
            if ( figure.action != "wait" || figure.oneShotStart != 0 || figure.hasEffect( CombatEffects::FROZEN ) )
                return false;
            CombatArmies::Figure probe = figure;
            probe.action = "fidget";
            if ( const AdvObject::Model * model = CombatArmies::poseModel( probe ); model == nullptr || model->frameCount() <= 0 )
                return false;
            figure.action = "fidget";
            figure.frame = 0;
            figure.oneShotStart = std::max<uint32_t>( now, 1 );
            return true;
        };
        // COMBAT.md 10j, FUN_00563870 (a battlefield timer, running only while the player chooses or looks, +0x500 2 / 3): each
        // time it fires, one creature stack picked at random among those looping their wait (alive, not Frozen) plays its fidget;
        // the next firing is the fidget's length + 1000 + rand % 2001 ms away (nobody to pick: 500 ms). 🟡 The first firing,
        // 500 ms into the battle, and whether heroes are among the candidates (left out here) are guesses.
        uint32_t idleFidgetAt = 0;
        const auto updateIdleFidget = [&]( const uint32_t now ) -> bool {
            if ( acting < 0 || walk.active() || exchange.active() || frozenFigure >= 0 )
                return false;
            if ( idleFidgetAt == 0 )
                idleFidgetAt = now + 500;
            if ( now < idleFidgetAt )
                return false;
            std::vector<size_t> candidates;
            for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                const CombatArmies::Figure & figure = scene.armies.figures[i];
                if ( !figure.stack.hero && figure.stack.count > 0 && figure.action == "wait" && !figure.hasEffect( CombatEffects::FROZEN ) )
                    candidates.push_back( i );
            }
            if ( candidates.empty() ) {
                idleFidgetAt = now + 500;
                return false;
            }
            CombatArmies::Figure & figure = scene.armies.figures[candidates[static_cast<size_t>( std::rand() ) % candidates.size()]];
            const bool started = startFidget( figure, now );
            uint32_t length = 0;
            if ( started ) {
                const AdvActor::Model * actor = AdvActor::combatModel( figure.stack.figure );
                const AdvActor::ActionGroup * group = actor != nullptr ? actor->group( "fidget" ) : nullptr;
                const AdvObject::Model * model = CombatArmies::poseModel( figure );
                length = static_cast<uint32_t>( ( model != nullptr ? model->frameCount() : 0 ) * 1000 / std::max( group != nullptr ? group->fps : 10, 1 ) );
            }
            idleFidgetAt = now + length + 1000 + static_cast<uint32_t>( std::rand() ) % 2001;
            return started;
        };
        int32_t hovered = -1;
        const auto updateHover = [&]( const engine4heroes::Point & mouse, const uint32_t now ) -> bool {
            bool changed = false;
            int32_t over = stackAt( mouse );
            if ( over >= 0 && !CombatTurns::alive( scene.armies.figures[static_cast<size_t>( over )] ) )
                over = -1;
            if ( over != hovered ) {
                hovered = over;
                if ( over >= 0 ) {
                    CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( over )];
                    const bool busy = ( walk.active() && walk.figure() == over ) || exchange.active() || over == frozenFigure;
                    if ( !busy && startFidget( figure, now ) )
                        changed = true;
                }
            }
            std::vector<size_t> targets;
            const bool choosing = acting >= 0 && scene.reach.figure >= 0 && !walk.active() && !exchange.active();
            // S4b: aiming an area spell, every stack its blast would take shows its target shadow (FUN_00717B40 -> FUN_00576BD0).
            if ( castingSpell >= 0 && aimsAtPoint( castingSpell ) && !walk.active() && !exchange.active() )
                targets = spellAim( castingSpell, mouse ).targets;
            else if ( castingSpell == 14 && !walk.active() && !exchange.active() ) {
                // S4d: the stacks Sparks would take from the place the cursor shows.
                int32_t sparked = -1;
                std::string refusal;
                if ( const CombatMelee::Place * place = sparksPlace( mouse, sparked, refusal ) )
                    targets = sparksVictims( place->row, place->col, place->angle );
            }
            else if ( choosing ) {
                int32_t meleeTarget = -1;
                if ( const int32_t shot = shotTarget( mouse ); shot >= 0 ) {
                    // FUN_00569310: an area shot takes everyone in its blast.
                    const CombatArmies::Figure & target = scene.armies.figures[static_cast<size_t>( shot )];
                    targets = CombatMelee::shotRadius( scene.armies.figures[static_cast<size_t>( acting )] ) > 0
                                  ? CombatMelee::blastVictims( scene.armies, static_cast<size_t>( acting ), target.positionX() + target.size * 8,
                                                               target.positionY() + target.size * 8 )
                                  : std::vector<size_t>{ static_cast<size_t>( shot ) };
                }
                else if ( const CombatMelee::Place * place = attackPlace( mouse, meleeTarget ) ) {
                    // The blow's area from the place it would strike from (C10b).
                    CombatArmies::Armies there = scene.armies;
                    there.figures[static_cast<size_t>( acting )].row = place->row;
                    there.figures[static_cast<size_t>( acting )].col = place->col;
                    targets = CombatMelee::areaVictims( there, static_cast<size_t>( acting ), static_cast<size_t>( meleeTarget ) );
                    targets.insert( targets.begin(), static_cast<size_t>( meleeTarget ) );
                }
            }
            // Nothing the action would hit (a friend, an enemy out of reach), or outside the choice: the stack under the mouse.
            if ( targets.empty() && over >= 0 )
                targets.push_back( static_cast<size_t>( over ) );
            for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                const bool targeted = std::find( targets.begin(), targets.end(), i ) != targets.end();
                if ( scene.armies.figures[i].targeted != targeted ) {
                    scene.armies.figures[i].targeted = targeted;
                    changed = true;
                }
            }
            return changed;
        };
        // A one-shot action (the hover fidget) plays its frames once at 1000 / fps (wait and fidget are not scaled by the combat
        // speed, COMBAT.md 12f), then the stack waits again; anything else posing it ends it.
        const auto advanceOneShots = [&]( const uint32_t now ) {
            for ( CombatArmies::Figure & figure : scene.armies.figures ) {
                if ( figure.oneShotStart == 0 )
                    continue;
                if ( figure.action != "fidget" ) {
                    figure.oneShotStart = 0;
                    continue;
                }
                const AdvActor::Model * actor = AdvActor::combatModel( figure.stack.figure );
                const AdvActor::ActionGroup * group = actor != nullptr ? actor->group( "fidget" ) : nullptr;
                const AdvObject::Model * model = CombatArmies::poseModel( figure );
                const int32_t frames = model != nullptr ? model->frameCount() : 0;
                const uint32_t frameMs = static_cast<uint32_t>( 1000 / std::max( group != nullptr ? group->fps : 10, 1 ) );
                const int32_t frame = static_cast<int32_t>( ( now - std::min( now, figure.oneShotStart ) ) / frameMs );
                if ( frame >= frames ) {
                    figure.action = "wait";
                    figure.frame = -1;
                    figure.oneShotStart = 0;
                }
                else
                    figure.frame = frame;
            }
        };
        std::string shownCursor;
        const auto updateCursor = [&]( const engine4heroes::Point & mouse, const uint32_t /*now*/ ) {
            // COMBAT.md 10i: a cursor's layers are its variants, picked by name (FUN_0058E0D0 / FUN_00590400) - not frames.
            std::string wanted = "normal";
            std::string layer;
            int32_t target = -1;
            if ( castingSpell >= 0 ) {
                // S1: over a stack the spell can be put on, the cast cursor (cursor.combat.cast).
                // S2: over a stack it cannot go on, no_cast (cursor.combat.no_cast).
                // S4b: an area spell - cast where the blast takes an enemy, else no_cast (FUN_00717B40: FUN_005743D0 / FUN_005743A0).
                if ( aimsAtPoint( castingSpell ) ) {
                    if ( const SpellAim aim = spellAim( castingSpell, mouse ); aim.valid )
                        wanted = aim.enemy ? "cast" : "no_cast";
                }
                else if ( castingSpell == 0x7B || castingSpell == 0x8E ) {
                    // S4e: cursor.combat.quicksand for Quicksand, the cast cursor for Smoke, on a cell of the field.
                    const CombatTurns::Cell cell = rawCell( mouse );
                    if ( layout.battlefield & mouse )
                        wanted = cell.first >= 0 && !CombatObstacles::edgeCell( cell.first, cell.second ) ? ( castingSpell == 0x7B ? "quicksand" : "cast" ) : "no_cast";
                }
                else if ( stagedSpell( castingSpell ) && spellStage == 1 ) {
                    // S5: the second pick - cursor.combat.teleport / displacement where the stack can go, sacrifice_client over the stack to get the life.
                    if ( castingSpell == 136 || castingSpell == 0x4F ) {
                        const int32_t over = stackAt( mouse );
                        const bool good = over >= 0 && over != stageTarget && CombatTurns::alive( scene.armies.figures[static_cast<size_t>( over )] )
                                          && scene.armies.figures[static_cast<size_t>( over )].side == scene.armies.figures[static_cast<size_t>( acting )].side
                                          && !scene.armies.figures[static_cast<size_t>( over )].stack.hero;
                        wanted = good ? ( castingSpell == 0x4F ? "martyr_client" : "sacrifice_client" ) : "no_cast";
                    }
                    else if ( layout.battlefield & mouse )
                        wanted = stageDestination( mouse ).first >= 0 ? ( castingSpell == 178 ? "teleport" : "displacement" ) : "no_cast";
                }
                else if ( castingSpell == 136 || castingSpell == 0x4F ) {
                    if ( const int32_t over = stackAt( mouse ); over >= 0 )
                        wanted = spellTargetValid( castingSpell, static_cast<size_t>( over ) ) ? ( castingSpell == 0x4F ? "martyr" : "sacrifice" ) : "no_cast";
                }
                else if ( castingSpell == 14 ) {
                    // S4d: Sparks - the sword the way the caster would face (FUN_0056F900), else no_cast.
                    int32_t sparked = -1;
                    std::string refusal;
                    if ( const CombatMelee::Place * place = sparksPlace( mouse, sparked, refusal ) ) {
                        wanted = std::string( "melee." ) + CombatMelee::cursorDirection( place->angle );
                        layer = "1";
                    }
                    else if ( layout.battlefield & mouse )
                        wanted = "no_cast";
                }
                else                 if ( const int32_t over = stackAt( mouse ); over >= 0 )
                    wanted = spellTargetValid( castingSpell, static_cast<size_t>( over ) ) ? "cast" : "no_cast";
            }
            else if ( const int32_t shot = shotTarget( mouse ); shot >= 0 ) {
                // FUN_00570BD0: the bow, its layer the shot's divisor ("1", "2", "4", "8"; FUN_00570960).
                wanted = "shoot";
                layer = std::to_string( CombatMelee::shotDivisor( scene.armies, scene.obstacleList, static_cast<size_t>( acting ), static_cast<size_t>( shot ) ) );
            }
            else if ( const CombatMelee::Place * strike = attackPlace( mouse, target ) ) {
                // FUN_0056F900: the sword pointing the way of the blow, its layer the turns it takes to get there (FUN_005714A0).
                wanted = std::string( "melee." ) + CombatMelee::cursorDirection( strike->angle );
                layer = std::to_string( std::max( scene.reach.turnsTo( strike->row, strike->col ), 1 ) );
            }
            else if ( const CombatMelee::Place * blow = gatePlace( mouse ) ) {
                // C16b: the gate is struck like a stack - the sword the way of the blow (heroes4.exe never loads cursor.combat.attack_gate).
                wanted = std::string( "melee." ) + CombatMelee::cursorDirection( blow->angle );
                layer = std::to_string( std::max( scene.reach.turnsTo( blow->row, blow->col ), 1 ) );
            }
            else if ( !walk.active() && !exchange.active() && scene.reach.figure >= 0 && hovered < 0 ) {
                // FUN_005718A0 / FUN_005715E0: walk, fly or teleport, the layer the turns it takes.
                const CombatTurns::Cell place = hoveredPlace( mouse );
                const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                if ( place.first >= 0 && scene.reach.reachableLater( place.first, place.second ) && ( place.first != figure.row || place.second != figure.col ) ) {
                    wanted = CombatTurns::teleports( figure ) ? "teleport" : CombatTurns::flies( figure ) ? "fly" : "walk"; // C10g: cursor.combat.teleport
                    layer = std::to_string( std::max( scene.reach.turnsTo( place.first, place.second ), 1 ) );
                }
            }
            // COMBAT.md 10h: over a stack of the player's own army nothing can be done to - the "?" (cursor.combat.info, +0x364).
            if ( wanted == "normal" && hovered >= 0 && !scene.armies.sides[static_cast<size_t>( scene.armies.figures[static_cast<size_t>( hovered )].side )].computer )
                wanted = "info";
            const std::string key = wanted + "/" + layer;
            if ( key == shownCursor )
                return;
            shownCursor = key;
            if ( wanted == "normal" ) {
                showCombatPointer();
                return;
            }
            static std::map<std::string, std::vector<std::pair<std::string, engine4heroes::Sprite>>> cursors;
            auto & layers = cursors[wanted];
            if ( layers.empty() )
                layers = loadNamedLayers( "layers.cursor.combat." + wanted + ".h4d" );
            engine4heroes::Point hotSpot{ 0, 0 };
            const engine4heroes::Sprite * shown = nullptr;
            for ( const auto & [name, sprite] : layers ) {
                if ( name == "hot_spot" )
                    hotSpot = { sprite.x(), sprite.y() };
                else if ( shown == nullptr || name == layer )
                    shown = &sprite; // the named layer, else the first
            }
            if ( shown == nullptr ) {
                showCombatPointer();
                return;
            }
            Cursor::Get().setCustomImage( *shown, hotSpot );
        };

        showCombatPointer();
        draw( 0 );
        display.render();

        // Headless check: H4_COMBAT_SHOT=<file.bmp> saves the screen as it opens and leaves it.
        if ( const char * shot = std::getenv( "H4_COMBAT_SHOT" ) ) {
            engine4heroes::save( display, shot );
            std::cout << "Saved the battle screen to " << shot << std::endl;
            // Headless: H4_DUMP_LAYER=<resource.h4d> lists a layout's pieces (name, position, size, marker or art).
            if ( const char * resource = std::getenv( "H4_DUMP_LAYER" ) ) {
                for ( const auto & [name, sprite] : loadNamedLayers( resource ) ) {
                    std::cout << "  piece " << name << " at " << sprite.x() << "," << sprite.y() << " " << sprite.width() << "x" << sprite.height()
                              << ( isRegionMarker( sprite ) ? " marker" : "" ) << std::endl;
                    // H4_DUMP_SAVE=<prefix> also saves each piece on a grey board as <prefix><name>.bmp.
                    if ( const char * prefix = std::getenv( "H4_DUMP_SAVE" ); prefix != nullptr && !sprite.empty() ) {
                        engine4heroes::Image board( sprite.width() + 8, sprite.height() + 8 );
                        engine4heroes::Fill( board, 0, 0, board.width(), board.height(), 0xFF808080u );
                        engine4heroes::Blit( sprite, board, 4, 4 );
                        engine4heroes::save( board, std::string( prefix ) + name + ".bmp" );
                    }
                }
            }
            // COMBAT.md 18l: H4_COMBAT_SPELLART=1 lists which spell effects have their animation (frames, ms per frame, canvas).
            if ( std::getenv( "H4_COMBAT_SPELLART" ) != nullptr ) {
                for ( const int32_t spell : { CombatEffects::STUN, CombatEffects::BLIND, CombatEffects::FROZEN, CombatEffects::BIND, CombatEffects::HYPNOTIZE,
                                              CombatEffects::CHARM, CombatEffects::STONE_GAZE, CombatEffects::DEVOUR, CombatEffects::PANIC, CombatEffects::POISON,
                                              CombatEffects::REGENERATION, CombatEffects::REBIRTH, CombatEffects::WEAKNESS, CombatEffects::CURSE, 0x2A, 0x47 } ) {
                    const SpellArt * art = spellArtOf( spell );
                    std::cout << "  spell art " << Game::Spells::info( spell ).name << ": ";
                    if ( art == nullptr )
                        std::cout << "none" << std::endl;
                    else
                        std::cout << art->animation.frames.size() << " frames, " << art->animation.frameMs << " ms, canvas " << art->right - art->left << "x"
                                  << art->bottom - art->top << std::endl;
                }
                for ( const char * name : { "hypnotize_effect", "berserk_effect" } ) {
                    const SpellArt * art = spellArt( name );
                    std::cout << "  spell art " << name << ": ";
                    if ( art == nullptr )
                        std::cout << "none" << std::endl;
                    else
                        std::cout << art->animation.frames.size() << " frames, " << art->animation.frameMs << " ms, canvas " << art->right - art->left << "x"
                                  << art->bottom - art->top << std::endl;
                }
            }
            // H4_COMBAT_ASK=retreat,surrender,options (any of them): the questions as text (with H4_AUTO_YES answered), the
            // Options dialog saved as <shot>.options.bmp (C8b).
            if ( const char * ask = std::getenv( "H4_COMBAT_ASK" ) ) {
                std::cout << "Surrender cost: " << surrenderCost( scene.armies, 0 ) << ", gold " << scene.armies.sides[0].gold << ", town \""
                          << scene.armies.sides[0].retreatTown << "\"" << std::endl;
                if ( std::strstr( ask, "retreat" ) != nullptr )
                    std::cout << "Retreat: " << ( askRetreat() ? "leaves" : "stays" ) << std::endl;
                if ( std::strstr( ask, "surrender" ) != nullptr )
                    std::cout << "Surrender: " << ( askSurrender() ? "leaves" : "stays" ) << std::endl;
                if ( std::strstr( ask, "options" ) != nullptr )
                    Game::showCombatOptionsDialog( combatOptions, std::string( shot ) + ".options.bmp" );
                // "menu": the mode menu of the first stack, as <shot>.menu.bmp (C8d).
                if ( std::strstr( ask, "menu" ) != nullptr )
                    if ( const PanelButton * b = buttonAt( "melee" ) ) {
                        draw( 0 );
                        showScrollMenu( { Game::Town::stringsText( "melee.combat" ), Game::Town::stringsText( "move.combat" ), Game::Town::stringsText( "ranged.combat" ) }, b->area,
                                        std::string( shot ) + ".menu.bmp" );
                    }
                // "hero": the played hero's dialog as <shot>.hero.bmp (C11c).
                if ( std::strstr( ask, "hero" ) != nullptr )
                    for ( const CombatArmies::Figure & figure : scene.armies.figures )
                        if ( figure.stack.hero && figure.side == 0 ) {
                            draw( 0 );
                            std::vector<std::pair<std::string, engine4heroes::Rect>> pieces;
                            drawCreatureDialog( display, figure, pieces );
                            engine4heroes::save( display, std::string( shot ) + ".hero.bmp" );
                            break;
                        }
                // "stack": each side's first creature stack's dialog as <shot>.stack<side>.bmp (C8c).
                if ( std::strstr( ask, "stack" ) != nullptr )
                    for ( int32_t side = 0; side < 2; ++side )
                        for ( const CombatArmies::Figure & figure : scene.armies.figures )
                            if ( figure.side == side && !figure.stack.hero && figure.stack.count > 0 ) {
                                draw( 0 );
                                std::vector<std::pair<std::string, engine4heroes::Rect>> pieces;
                                drawCreatureDialog( display, figure, pieces );
                                engine4heroes::save( display, std::string( shot ) + ".stack" + std::to_string( side ) + ".bmp" );
                                break;
                            }
            }
            // H4_COMBAT_MOVE=<row>,<col>[,grid]: the acting stack walks to that place (its anchor cell); the
            // screen is saved as <shot>.walk.bmp halfway and <shot>.moved.bmp after, with the next turn's reach.
            if ( const char * move = std::getenv( "H4_COMBAT_MOVE" ); move != nullptr && acting >= 0 ) {
                const int32_t row = std::atoi( move );
                const char * comma = std::strchr( move, ',' );
                const int32_t col = comma != nullptr ? std::atoi( comma + 1 ) : -1;
                scene.showGrid = std::strstr( move, "grid" ) != nullptr;
                // C10g: H4_COMBAT_TYPES=<mover creature>,<enemy creature> gives the mover and the enemies those creatures' numbers
                // and abilities (their figures stay); H4_COMBAT_PUT=<row>,<col> stands the first enemy there.
                if ( const char * types = std::getenv( "H4_COMBAT_TYPES" ) ) {
                    int32_t mine = -1, theirs = -1;
                    std::sscanf( types, "%d,%d", &mine, &theirs );
                    for ( int32_t guard = 0; guard < 20 && acting >= 0; ++guard ) {
                        const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                        if ( !scene.armies.sides[static_cast<size_t>( figure.side )].computer && CombatMelee::fights( figure ) )
                            break;
                        endTurn( 0 );
                    }
                    CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                    for ( CombatArmies::Figure & figure : scene.armies.figures ) {
                        const int32_t creature = &figure == &self ? mine : figure.side != self.side ? theirs : -1;
                        if ( creature < 0 || figure.stack.hero )
                            continue;
                        figure.stack.creature = creature;
                        figure.stack.flying = CombatMelee::hasAbility( figure, "flying" );
                        if ( const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( creature ) )
                            figure.stack.movement = info->move * 100;
                        CombatEffects::prepare( figure );
                    }
                }
                if ( const char * put = std::getenv( "H4_COMBAT_PUT" ) ) {
                    for ( CombatArmies::Figure & figure : scene.armies.figures )
                        if ( figure.side != scene.armies.figures[static_cast<size_t>( acting )].side && CombatMelee::fights( figure ) ) {
                            std::sscanf( put, "%d,%d", &figure.row, &figure.col );
                            break;
                        }
                }
                scene.reach = CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList );
                std::vector<CombatTurns::Cell> path = scene.reach.path( row, col );
                if ( path.empty() ) {
                    // Not a place it can reach: the nearest that is.
                    int32_t best = -1;
                    for ( int32_t r = 0; r < CombatObstacles::gridRowCount; ++r )
                        for ( int32_t c = 0; c < 128; ++c )
                            if ( scene.reach.reachable( r, c ) ) {
                                const int32_t distance = ( r - row ) * ( r - row ) + ( c - col ) * ( c - col );
                                if ( best < 0 || distance < best ) {
                                    best = distance;
                                    path = scene.reach.path( r, c );
                                }
                            }
                    if ( !path.empty() )
                        std::cout << "  " << row << "," << col << " cannot be reached; the nearest place that can: " << path.back().first << ","
                                  << path.back().second << std::endl;
                }
                std::cout << "Move to " << row << "," << col << ": " << ( path.empty() ? std::string( "not reachable" ) : std::to_string( path.size() - 1 ) + " steps" )
                          << ( path.empty() ? std::string() : ", cost " + std::to_string( scene.reach.cost[static_cast<size_t>( CombatTurns::cellIndex( path.back().first, path.back().second ) )] ) )
                          << " of " << scene.reach.movement << std::endl;
                if ( std::getenv( "H4_COMBAT_MOVE_STEPS" ) != nullptr ) // C16d check: each step's cost and whether it stands on a tower
                    for ( const auto & [pr, pc] : path )
                        std::cout << "  " << pr << "," << pc << " cost " << scene.reach.cost[static_cast<size_t>( CombatTurns::cellIndex( pr, pc ) )] << " tower "
                                  << CombatSiege::towerAt( pr, pc, scene.armies.figures[static_cast<size_t>( acting )].size ) << std::endl;
                for ( size_t i = 1; i < path.size(); ++i ) {
                    const uint32_t stepCost = scene.reach.cost[static_cast<size_t>( CombatTurns::cellIndex( path[i].first, path[i].second ) )]
                                              - scene.reach.cost[static_cast<size_t>( CombatTurns::cellIndex( path[i - 1].first, path[i - 1].second ) )];
                    if ( stepCost > 150 )
                        std::cout << "  step to " << path[i].first << "," << path[i].second << " costs " << stepCost << " (zone of control)" << std::endl;
                }
                if ( path.size() > 1 ) {
                    CombatEffects::release( scene.armies, static_cast<size_t>( acting ) ); // C10f: a mantis that moves lets go
                    walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), 0 );
                    scene.reach = CombatTurns::Reach{};
                    uint32_t t = 0;
                    bool savedHalf = false;
                    std::string lastAction;
                    while ( walk.update( scene.armies, t ) ) {
                        const CombatArmies::Figure & walker = scene.armies.figures[static_cast<size_t>( walk.figure() )];
                        if ( walker.action != lastAction ) {
                            lastAction = walker.action;
                            std::cout << "  " << t << " ms: " << walker.action << " at " << walker.positionX() / 16 << "," << walker.positionY() / 16 << " facing "
                                      << walker.facing << std::endl;
                        }
                        if ( !savedHalf && t >= 600 ) {
                            savedHalf = true;
                            ground = scene.render( t );
                            draw( t );
                            engine4heroes::save( display, std::string( shot ) + ".walk.bmp" );
                            std::cout << "  at " << t << " ms: " << walker.action << " frame " << walker.frame << " facing " << walker.facing << " at "
                                      << walker.positionX() << "," << walker.positionY() << std::endl;
                        }
                        t += 20;
                    }
                    walk = CombatTurns::Walk{};
                    std::cout << "  arrived after " << t << " ms" << std::endl;
                    endTurn( t );
                    ground = scene.render( t );
                    draw( t );
                    engine4heroes::save( display, std::string( shot ) + ".moved.bmp" );
                }
            }
            // COMBAT.md 10h: H4_COMBAT_HOVER=<side>,<slot> points the mouse at that stack's centre: the hover's fidget (logged frame
            // by frame, <shot>.hover.bmp halfway) and the targets, the cursor's name.
            if ( const char * value = std::getenv( "H4_COMBAT_HOVER" ) ) {
                int32_t side = 0, slot = 0, skip = 0;
                std::sscanf( value, "%d,%d,%d", &side, &slot, &skip );
                for ( int32_t i = 0; i < skip && acting >= 0; ++i )
                    endTurn( 0 ); // a third number: that many turns passed first (to point as a later stack)
                if ( skip > 0 && acting >= 0 )
                    scene.reach = CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList );
                for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                    const CombatArmies::Figure & figure = scene.armies.figures[i];
                    if ( figure.side != side || figure.slot != slot )
                        continue;
                    const int32_t cx = figure.positionX() + figure.size * 8, cy = figure.positionY() + figure.size * 8;
                    const int32_t z = CombatObstacles::heightAt( scene.field, cx, cy );
                    const int32_t fieldX = cy - cx + Battlefield::fieldWidth / 2;
                    const int32_t fieldY = ( cx + cy ) / 2 - ( CombatObstacles::gridRowCount * 16 - Battlefield::fieldHeight ) / 2 - z + scene.field.viewRaise;
                    const engine4heroes::Point mouse{ layout.battlefield.x + fieldX * ground.width() / Battlefield::fieldWidth,
                                                      layout.battlefield.y + fieldY * ground.height() / Battlefield::fieldHeight };
                    uint32_t t = 1000;
                    updateHover( mouse, t );
                    updateCursor( mouse, t );
                    std::cout << "Hover over " << ( side == 0 ? "attacker" : "defender" ) << " slot " << slot << ": the stack under the mouse is "
                              << hovered << ", cursor " << shownCursor << ", targeted:";
                    for ( size_t j = 0; j < scene.armies.figures.size(); ++j )
                        if ( scene.armies.figures[j].targeted )
                            std::cout << " " << j;
                    std::cout << std::endl;
                    bool saved = false;
                    for ( int32_t guard = 0; guard < 500 && scene.armies.figures[i].oneShotStart != 0; ++guard ) {
                        advanceOneShots( t );
                        if ( !saved && scene.armies.figures[i].frame >= 3 ) {
                            saved = true;
                            ground = scene.render( t );
                            draw( t );
                            engine4heroes::save( display, std::string( shot ) + ".hover.bmp" );
                        }
                        t += 20;
                    }
                    std::cout << "  " << scene.armies.figures[i].action << " again after " << t - 1000 << " ms" << std::endl;
                }
            }
            // C10c: H4_COMBAT_EFFECT=<side>,<slot>,<spell>[;...] puts that spell effect on the stack first (as if not acting).
            if ( const char * value = std::getenv( "H4_COMBAT_EFFECT" ) ) {
                for ( const char * at = value; at != nullptr && *at != '\0'; ) {
                    int32_t side = -1, slot = -1, spell = -1;
                    std::sscanf( at, "%d,%d,%d", &side, &slot, &spell );
                    for ( CombatArmies::Figure & figure : scene.armies.figures )
                        if ( figure.side == side && figure.slot == slot && spell >= 0 ) {
                            CombatEffects::add( figure, spell, false, spell == CombatEffects::GUARDIAN_ANGEL ? CombatEffects::guardianAngelPower( figure ) : 0 );
                            CombatMelee::Numbers numbers;
                            CombatMelee::numbers( figure, numbers );
                            std::cout << "  " << ( side == 0 ? "attacker" : "defender" ) << " slot " << slot << " gets " << Game::Spells::info( spell ).name
                                      << " (hit points " << numbers.hitPoints << ", damage " << numbers.damageLow << "-" << numbers.damageHigh << ", speed "
                                      << CombatEffects::speed( figure ) << ", freeze " << CombatMelee::hasAbility( figure, "freeze" ) << ")" << std::endl;
                        }
                    at = std::strchr( at, ';' );
                    if ( at != nullptr )
                        ++at;
                }
                // COMBAT.md 18l: the screen with the looped effect animations over the stacks.
                ground = scene.render( 400 );
                draw( 400 );
                engine4heroes::save( display, std::string( shot ) + ".effects.bmp" );
                // COMBAT.md 16d: with H4_COMBAT_ASK=stack, each stack's dialog with its spells as <shot>.spells<side>-<slot>.bmp.
                if ( const char * ask = std::getenv( "H4_COMBAT_ASK" ); ask != nullptr && std::strstr( ask, "stack" ) != nullptr )
                    for ( const CombatArmies::Figure & figure : scene.armies.figures )
                        if ( !figure.effects.empty() ) {
                            draw( 0 );
                            std::vector<std::pair<std::string, engine4heroes::Rect>> pieces;
                            drawCreatureDialog( display, figure, pieces );
                            engine4heroes::save( display, std::string( shot ) + ".spells" + std::to_string( figure.side ) + "-" + std::to_string( figure.slot ) + ".bmp" );
                            // More than four on a list: the second page as <...>.page2.bmp.
                            const std::array<std::vector<int32_t>, 2> lists = stackSpellLists( figure );
                            if ( lists[0].size() > 4 || lists[1].size() > 4 ) {
                                draw( 0 );
                                drawCreatureDialog( display, figure, pieces, { 1, 1 }, 1 );
                                engine4heroes::save( display, std::string( shot ) + ".spells" + std::to_string( figure.side ) + "-" + std::to_string( figure.slot ) + ".page2.bmp" );
                            }
                        }
            }
            // C10f: H4_COMBAT_LOSE=<side>,<slot>,<n>[;<side>,<slot>,<n>...] takes n creatures off the stack first (its starting count stays).
            if ( const char * value = std::getenv( "H4_COMBAT_LOSE" ) ) {
                for ( const char * at = value; at != nullptr && *at != '\0'; ) {
                    int32_t side = -1, slot = -1, lost = 0;
                    std::sscanf( at, "%d,%d,%d", &side, &slot, &lost );
                    for ( CombatArmies::Figure & figure : scene.armies.figures )
                        if ( figure.side == side && figure.slot == slot ) {
                            // S5: n of at least the count kills the stack (its dead to raise); a negative n wounds the top creature by -n.
                            if ( lost < 0 )
                                figure.wounds = -lost;
                            else
                                figure.stack.count = lost >= figure.stack.count ? 0 : figure.stack.count - lost;
                        }
                    at = std::strchr( at, ';' );
                    if ( at != nullptr )
                        ++at;
                }
            }
            // C12c: H4_COMBAT_LEAVE=retreat|surrender leaves the battle that way: the results dialog is saved as <shot>.results.bmp and the outcome returned.
            if ( const char * how = std::getenv( "H4_COMBAT_LEAVE" ) ) {
                const bool retreat = std::strcmp( how, "retreat" ) == 0;
                const ResultInfo ended{ retreat ? 1 : 2, scene.armies.sides[0].retreatTown };
                draw( 0 );
                showCombatResults( scene.armies, 1, &ended );
                return finish( retreat ? CombatOutcome::RETREATED : CombatOutcome::SURRENDERED );
            }
            // C12a: H4_COMBAT_END=<winner side, -1 both> kills the other side's stacks (the winner's lose a third) and shows the
            // results dialog as <shot>.results.bmp.
            if ( const char * value = std::getenv( "H4_COMBAT_END" ) ) {
                const int32_t winner = std::atoi( value );
                for ( CombatArmies::Figure & figure : scene.armies.figures )
                    figure.stack.count = ( winner >= 0 && figure.side == winner ) ? std::max( figure.stack.hero ? 1 : 0, figure.startCount - figure.startCount / 3 ) : 0;
                if ( std::getenv( "H4_COMBAT_HERODIES" ) != nullptr ) // C12b: the played hero falls in the won battle
                    for ( CombatArmies::Figure & figure : scene.armies.figures )
                        if ( figure.side == 0 && figure.stack.hero )
                            figure.stack.count = 0;
                draw( 0 );
                showCombatResults( scene.armies, winner );
                return finish( winner < 0 ? CombatOutcome::BOTH_DIED : winner == 0 ? CombatOutcome::WON : CombatOutcome::LOST );
            }
            // Headless: H4_VIDEO_TEST=<name> decodes the Bink video bink.<name>.h4d and saves its 1st, 20th and last pictures as
            // <shot>.video<n>.bmp, listing its size, speed, length and audio.
            if ( const char * name = std::getenv( "H4_VIDEO_TEST" ) ) {
                if ( auto player = Video::Player::open( name ) ) {
                    engine4heroes::Image picture;
                    int32_t count = 0, lastMs = 0;
                    size_t audioSamples = 0;
                    for ( int32_t ms = player->next( picture ); ms >= 0; ms = player->next( picture ), ++count ) {
                        lastMs = ms;
                        audioSamples += player->takeAudio().size();
                        if ( count == 0 || count == 19 )
                            engine4heroes::save( picture, std::string( shot ) + ".video" + std::to_string( count ) + ".bmp" );
                    }
                    engine4heroes::save( picture, std::string( shot ) + ".videolast.bmp" );
                    std::cout << "  video " << name << ": " << player->width() << "x" << player->height() << " at " << player->framesPerSecond() << " fps, " << count << " pictures, "
                              << lastMs << " ms, audio " << audioSamples / 2 << " samples at " << player->audioRate() << " Hz" << std::endl;
                }
                else {
                    std::cout << "  video " << name << ": cannot be opened" << std::endl;
                }
            }
            // Headless: H4_ACTOR_TEST=<resource> (an adv_actor) saves the first picture of its idle group's first facing that has art as <shot>.actor.bmp.
            if ( const char * resource = std::getenv( "H4_ACTOR_TEST" ) ) {
                if ( const AdvActor::Model * actor = AdvActor::model( resource ); actor != nullptr )
                    for ( const AdvActor::ActionGroup & group : actor->groups ) {
                        std::cout << "  group " << group.name << " fps " << group.fps << ":";
                        for ( const std::string & facing : group.facings )
                            std::cout << " [" << facing << "]";
                        std::cout << std::endl;
                    }
                if ( const AdvActor::Model * actor = AdvActor::model( resource ); actor != nullptr && actor->idleGroup() != nullptr ) {
                    for ( const std::string & facing : actor->idleGroup()->facings ) {
                        const AdvActor::Sequence * sequence = facing.empty() ? nullptr : AdvActor::sequence( facing );
                        if ( sequence == nullptr || sequence->frames.empty() )
                            continue;
                        const size_t pick = std::getenv( "H4_ACTOR_FRAME" ) != nullptr ? std::min( sequence->frames.size() - 1, static_cast<size_t>( std::atoi( std::getenv( "H4_ACTOR_FRAME" ) ) ) ) : 0;
                        const engine4heroes::Sprite & frame = sequence->frames[pick];
                        std::cout << "  actor " << resource << ": " << sequence->frames.size() << " images, first " << frame.width() << "x" << frame.height() << " at " << frame.x() << "," << frame.y() << std::endl;
                        engine4heroes::Image board( frame.width() + 8, frame.height() + 8 );
                        engine4heroes::Fill( board, 0, 0, board.width(), board.height(), 0xFF808080u );
                        engine4heroes::Blit( frame, board, 4, 4 );
                        engine4heroes::save( board, std::string( shot ) + ".actor.bmp" );
                        break;
                    }
                }
                else {
                    std::cout << "  actor " << resource << ": not found" << std::endl;
                }
            }
            // Headless: H4_SPELL_LIST=1 lists the combat spells of the table (id, keyword, name, level, cost, school, power, flags, the help's start).
            if ( std::getenv( "H4_SPELL_LIST" ) != nullptr )
                for ( int32_t spell = 0; spell < Game::Spells::COUNT; ++spell ) {
                    const Game::Spells::Info & info = Game::Spells::info( spell );
                    if ( info.level <= 0 || ( !info.combat && std::strcmp( std::getenv( "H4_SPELL_LIST" ), "all" ) != 0 ) )
                        continue;
                    std::cout << "  spell " << spell << " " << info.keyword << " \"" << info.name << "\" L" << info.level << " cost " << info.cost << " school " << info.school << " power "
                              << info.powerBase << "/" << info.powerIncrease << "/" << info.powerPerLevel << ( info.adventure ? " ADV" : "" ) << ( info.combat ? " CMB" : "" )
                              << ( info.teachable ? " teach" : "" ) << ( info.damage ? " damage" : "" ) << ( info.blessing ? " blessing" : "" )
                              << ( info.curse ? " curse" : "" ) << ( info.summoning ? " summoning" : "" ) << ( info.enemies ? " enemies" : "" ) << ( info.friends ? " friends" : "" )
                              << ( castableSpell( spell ) ? " CASTABLE" : " not-castable" ) << " | " << info.helpText.substr( 0, 110 ) << std::endl;
                }
            // S1 headless: H4_COMBAT_CAST=<spell>,<side>,<slot> lets the played hero cast the spell on that stack and plays one more turn.
            if ( const char * cast = std::getenv( "H4_COMBAT_CAST" ); cast != nullptr && acting >= 0 ) {
                int32_t spell = -1, side = 0, slot = 0;
                std::sscanf( cast, "%d,%d,%d", &spell, &side, &slot );
                for ( int32_t guard = 0; guard < 20 && acting >= 0 && !( scene.armies.figures[static_cast<size_t>( acting )].stack.hero && scene.armies.figures[static_cast<size_t>( acting )].side == 0 ); ++guard )
                    endTurn( 0 );
                // S7 headless: H4_COMBAT_CASTER=<side>,<slot>[,<creature>] - that stack casts instead of the hero (made that creature first, its spell
                // points and figure the creature's).
                if ( const char * by = std::getenv( "H4_COMBAT_CASTER" ) ) {
                    int32_t casterSide = 0, casterSlot = 0, creature = -1;
                    std::sscanf( by, "%d,%d,%d", &casterSide, &casterSlot, &creature );
                    for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                        CombatArmies::Figure & figure = scene.armies.figures[i];
                        if ( figure.side != casterSide || figure.slot != casterSlot )
                            continue;
                        if ( creature >= 0 && !figure.stack.hero ) {
                            figure.stack.creature = creature;
                            figure.stack.figure = AdvActor::creatureCombatResource( creature );
                            figure.spellPoints = creatureMaxSpellPoints( figure );
                        }
                        for ( CombatArmies::Figure & other : scene.armies.figures )
                            other.active = false;
                        figure.active = true;
                        acting = static_cast<int32_t>( i );
                        refreshCreatureSpells( figure );
                        std::cout << "  caster: " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ", " << figure.spellPoints << " spell points, spells";
                        for ( const auto & [known, power] : figure.stack.spells )
                            std::cout << " " << Game::Spells::info( known ).name << "(" << power << ")";
                        std::cout << std::endl;
                        std::cout << "  Cast Spell button: " << ( castButtonShown() ? "live" : "greyed out" ) << std::endl;
                        draw( 0 );
                        engine4heroes::save( display, std::string( shot ) + ".caster.bmp" );
                    }
                }
                int32_t picked = -1;
                for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                    if ( scene.armies.figures[i].side == side && scene.armies.figures[i].slot == slot )
                        picked = static_cast<int32_t>( i );
                castingSpell = spell;
                castingPotion = std::getenv( "H4_COMBAT_DRINK" ) != nullptr; // L3 headless: with H4_COMBAT_DRINK=1 the cast is a potion of the hero's drunk
                // I6 headless: with H4_COMBAT_WAND=1 the cast comes from the hero's worn wand of that spell (its points printed).
                if ( std::getenv( "H4_COMBAT_WAND" ) != nullptr && acting >= 0 ) {
                    const std::vector<Game::CombatArmy::Stack::Charges> & wands = scene.armies.figures[static_cast<size_t>( acting )].stack.charges;
                    for ( size_t c = 0; c < wands.size(); ++c ) {
                        std::cout << "  wand " << wands[c].artifact << ": spell " << wands[c].spell << ", " << wands[c].points << " / " << wands[c].maximum << " points, +"
                                  << wands[c].regain << " a round" << std::endl;
                        if ( wands[c].spell == spell )
                            castingCharges = static_cast<int32_t>( c );
                    }
                }
                if ( picked >= 0 && acting >= 0 )
                    std::cout << "  target check: " << spellTargetCheck( spell, static_cast<size_t>( picked ) ).second << std::endl;
                // S4d: Sparks at that stack - from the place nearest its centre the hero reaches, put there at once (the walk skipped).
                if ( acting >= 0 && picked >= 0 && spell == 14 ) {
                    // With H4_COMBAT_PUT=<row>,<col> the target stands there first.
                    if ( const char * put = std::getenv( "H4_COMBAT_PUT" ) ) {
                        std::sscanf( put, "%d,%d", &scene.armies.figures[static_cast<size_t>( picked )].row, &scene.armies.figures[static_cast<size_t>( picked )].col );
                        scene.reach = CombatTurns::Reach{};
                    }
                    const CombatArmies::Figure & at = scene.armies.figures[static_cast<size_t>( picked )];
                    if ( scene.reach.figure != acting )
                        scene.reach = CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList );
                    const std::vector<CombatMelee::Place> places = CombatMelee::places( scene.armies, scene.reach, static_cast<size_t>( picked ), true );
                    const CombatMelee::Place * place = CombatMelee::choose( places, at, at.row * 16 + at.size * 8, at.col * 16 + at.size * 8 );
                    if ( place == nullptr )
                        std::cout << "  " << spellText( "no_angle.sparks", 14, picked ) << std::endl;
                    else if ( scene.reach.turnsTo( place->row, place->col ) > 1 )
                        std::cout << "  " << spellText( "too_far.sparks", 14, picked ) << " (" << scene.reach.turnsTo( place->row, place->col ) << " turns)" << std::endl;
                    else {
                        scene.armies.figures[static_cast<size_t>( acting )].row = place->row;
                        scene.armies.figures[static_cast<size_t>( acting )].col = place->col;
                        castSparks( place->angle, 0 );
                        if ( exchange.active() ) {
                            uint32_t t = 100000;
                            while ( exchange.update( scene.armies, t ) )
                                t += 20;
                            finishExchange( t );
                        }
                    }
                }
                // S4e headless: Quicksand / Smoke at H4_COMBAT_PUT=<row>,<col>, then the hero's reach and a shot's divisor through it printed.
                else if ( acting >= 0 && ( spell == 0x7B || spell == 0x8E ) ) {
                    int32_t a = -1, b = -1;
                    if ( const char * put = std::getenv( "H4_COMBAT_PUT" ) )
                        std::sscanf( put, "%d,%d", &a, &b );
                    std::cout << "  " << Game::Spells::info( spell ).name << ": " << ( castPatch( spell, { a, b }, 0 ) ? "cast" : "refused" ) << std::endl;
                    ground = scene.render( 0 );
                    draw( 0 );
                    engine4heroes::save( display, std::string( shot ) + ".patch.bmp" );
                }
                // S5 headless: Teleport / Displacement / Sacrifice on that stack, H4_COMBAT_PUT=<row>,<col> the anchor it goes to (for Sacrifice <side>,<slot> of
                // the stack that gets the life).
                else if ( acting >= 0 && picked >= 0 && stagedSpell( spell ) ) {
                    const engine4heroes::Point inside{ layout.battlefield.x + layout.battlefield.width / 2, layout.battlefield.y + layout.battlefield.height / 2 };
                    stageForceStack = picked;
                    std::cout << "  first pick: " << ( stageClick( inside, 0 ) ? "taken" : "refused" ) << std::endl;
                    int32_t a = -1, b = -1;
                    if ( const char * put = std::getenv( "H4_COMBAT_PUT" ) )
                        std::sscanf( put, "%d,%d", &a, &b );
                    if ( spell == 136 || spell == 0x4F ) {
                        for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                            if ( scene.armies.figures[i].side == a && scene.armies.figures[i].slot == b )
                                stageForceCell = { static_cast<int32_t>( i ), 0 };
                    }
                    else
                        stageForceCell = { a, b };
                    std::cout << "  second pick: " << ( stageClick( inside, 0 ) ? "cast" : "refused" ) << std::endl;
                    stageForceStack = -1;
                    stageForceCell = { -1, -1 };
                    if ( exchange.active() ) {
                        uint32_t t = 100000;
                        while ( exchange.update( scene.armies, t ) )
                            t += 20;
                        finishExchange( t );
                    }
                    for ( const CombatArmies::Figure & figure : scene.armies.figures )
                        std::cout << "  " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": " << figure.stack.count << " at " << figure.row << ","
                                  << figure.col << std::endl;
                }
                // S4b: an area spell is aimed at that stack's centre cell (Fire Ring: at the stack).
                else if ( acting >= 0 && picked >= 0 && aimsAtPoint( spell ) ) {
                    const CombatArmies::Figure & at = scene.armies.figures[static_cast<size_t>( picked )];
                    const SpellAim aim = spellAimAt( spell, at.row + at.size / 2, at.col + at.size / 2, picked );
                    std::cout << "  aim: " << aim.targets.size() << " stacks, " << ( aim.enemy ? "an enemy among them" : "no enemy" ) << ( aim.unseen ? ", the caster cannot see the point" : "" ) << std::endl;
                    if ( !castBlastAt( aim, 0 ) )
                        std::cout << "  " << Game::Town::stringsText( "no_enemies.spells" ) << std::endl;
                    if ( exchange.active() ) {
                        uint32_t t = 100000;
                        while ( exchange.update( scene.armies, t ) )
                            t += 20;
                        finishExchange( t );
                    }
                }
                // S5a: a summon is cast at once, <slot> times (at least once) by the same hero; then every stack's place and count.
                else if ( acting >= 0 && summonSpell( spell ) ) {
                    const int32_t hero = acting;
                    for ( int32_t k = 0; k < std::max( 1, slot ); ++k ) {
                        acting = hero;
                        castThisTurn = false;
                        castingSpell = spell;
                        castSummon( 0 );
                    }
                    for ( const CombatArmies::Figure & figure : scene.armies.figures )
                        std::cout << "  " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": " << figure.stack.count << "x#"
                                  << figure.stack.creature << " (of " << figure.startCount << ", size " << figure.size << ") at " << figure.row << "," << figure.col
                                  << " id " << figure.id << std::endl;
                    ground = scene.render( 0 );
                    draw( 0 );
                    engine4heroes::save( display, std::string( shot ) + ".summoned.bmp" );
                }
                // S4: an army spell (the side and slot are not used) is cast at once.
                else if ( acting >= 0 && armySpell( spell ) ) {
                    castArmySpell( 0 );
                    if ( exchange.active() ) {
                        uint32_t t = 100000;
                        while ( exchange.update( scene.armies, t ) )
                            t += 20;
                        finishExchange( t );
                    }
                }
                else if ( picked >= 0 && acting >= 0 && spellTargetValid( spell, static_cast<size_t>( picked ) ) && std::getenv( "H4_COMBAT_CASTANIM" ) != nullptr ) {
                    // S6 headless: with H4_COMBAT_CASTANIM=1 the cast plays as in the game - the caster's animation (<shot>.cast.bmp at its key frame), the
                    // missile (<shot>.missile.bmp in flight), the damage.
                    startSpellOn( picked, 1000 );
                    bool castSaved = false, missileSaved = false;
                    for ( uint32_t t = 1000; ( castPlay.figure >= 0 || exchange.active() ) && t < 60000; t += 20 ) {
                        const bool keyNext = castPlay.figure >= 0 && castPlay.apply && t + 20 >= castPlay.key;
                        advanceCast( t );
                        if ( exchange.active() ) {
                            scene.missiles = exchange.missiles( scene.field, t );
                            const bool going = exchange.update( scene.armies, t );
                            spawnNumbers( exchange, t );
                            numbersShown = exchange.losses().size();
                            if ( !going )
                                finishExchange( t );
                        }
                        if ( ( keyNext && !castSaved ) || ( !missileSaved && !scene.missiles.empty() ) ) {
                            const bool missileShot = castSaved;
                            ( missileShot ? missileSaved : castSaved ) = true;
                            ground = scene.render( t );
                            draw( t );
                            engine4heroes::save( display, std::string( shot ) + ( missileShot ? ".missile.bmp" : ".cast.bmp" ) );
                            std::cout << "  saved " << ( missileShot ? "the missile" : "the cast" ) << " at " << t << " ms" << std::endl;
                        }
                    }
                }
                else if ( picked >= 0 && acting >= 0 && spellTargetValid( spell, static_cast<size_t>( picked ) ) ) {
                    castSpellOn( picked, 0 );
                    if ( exchange.active() ) {
                        uint32_t t = 100000;
                        while ( exchange.update( scene.armies, t ) )
                            t += 20;
                        finishExchange( t );
                    }
                }
                else
                    std::cout << "  cannot cast spell " << spell << " on side " << side << " slot " << slot << std::endl;
                for ( const CombatArmies::Figure & figure : scene.armies.figures ) {
                    std::cout << "  " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": effects";
                    for ( const CombatArmies::Figure::SpellEffect & effect : figure.effects )
                        std::cout << " " << Game::Spells::info( effect.spell ).name << "(" << effect.turns << ", power " << effect.power << ")";
                    std::cout << ", spell points " << ( figure.stack.hero ? figure.stack.spellPoints : figure.spellPoints ) << std::endl;
                }
            }
            // C13a headless: H4_COMBAT_AIRUN=<turns> lets the computer's rule play both sides for that many stack turns (animations skipped) and lists the stacks.
            // C13c headless: H4_COMBAT_GIVEUP=1 turns Auto Combat on and asks the give-up test for the acting stack (H4_AUTO_YES answers yes).
            if ( std::getenv( "H4_COMBAT_GIVEUP" ) != nullptr ) {
                autoCombat = true;
                const int32_t wasActing = acting;
                if ( acting >= 0 && scene.armies.figures[static_cast<size_t>( acting )].side != 0 )
                    for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                        if ( scene.armies.figures[i].side == 0 && CombatTurns::alive( scene.armies.figures[i] ) ) {
                            acting = static_cast<int32_t>( i );
                            break;
                        }
                const int32_t leave = suggestGiveUp();
                std::cout << "Give up: " << ( leave == 1 ? "retreats" : leave == 2 ? "surrenders" : "fights on" ) << std::endl;
                for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                    if ( scene.armies.figures[i].side == 1 && CombatTurns::alive( scene.armies.figures[i] ) ) {
                        acting = static_cast<int32_t>( i );
                        break;
                    }
                const int32_t gone = enemyGivesUp();
                std::cout << "The enemy: " << ( gone == 5 ? "retreats" : gone == 6 ? "surrenders" : "fights on" ) << std::endl;
                if ( gone != 0 && std::string( std::getenv( "H4_COMBAT_GIVEUP" ) ) == "2" ) { // =2: the battle ends that way
                    const ResultInfo ended{ gone, scene.armies.sides[1].retreatTown, gone == 6 ? surrenderCost( scene.armies, 1 ) : 0 };
                    draw( 0 );
                    showCombatResults( scene.armies, 0, &ended );
                    return finish( gone == 5 ? CombatOutcome::ENEMY_RETREATED : CombatOutcome::ENEMY_SURRENDERED );
                }
                acting = wasActing;
                autoCombat = false;
            }
            if ( const char * runs = std::getenv( "H4_COMBAT_AIRUN" ) ) {
                const uint32_t t = simulate( std::atoi( runs ) );
                std::cout << "After " << runs << " turns:" << std::endl;
                for ( const CombatArmies::Figure & figure : scene.armies.figures )
                    std::cout << "  " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": " << figure.stack.count << " left (of " << figure.startCount << ") at "
                              << figure.row << "," << figure.col << std::endl;
                if ( endAt != 0 )
                    std::cout << "The battle is over: " << ( endWinner < 0 ? "everyone died" : endWinner == 0 ? "the attacker won" : "the defender won" ) << std::endl;
                ground = scene.render( t );
                draw( t );
                engine4heroes::save( display, std::string( shot ) + ".airun.bmp" );
            }
            // C11a: H4_COMBAT_WOUND=<side>,<slot>,<hit points> wounds that stack (the hero has 100 at level 1) before the check.
            if ( const char * value = std::getenv( "H4_COMBAT_WOUND" ) ) {
                int32_t side = -1, slot = -1, wound = 0;
                std::sscanf( value, "%d,%d,%d", &side, &slot, &wound );
                for ( CombatArmies::Figure & figure : scene.armies.figures )
                    if ( figure.side == side && figure.slot == slot )
                        figure.wounds = wound;
            }
            // C10b: H4_COMBAT_CROWD=1 brings the target's friends round it (beside, behind, before) for the area attacks' checks;
            // =2 also brings one of the attacker's friends behind it; a second number gives them all that creature's numbers.
            const auto crowd = [&]( const int32_t target ) {
                const char * value = std::getenv( "H4_COMBAT_CROWD" );
                if ( value == nullptr || acting < 0 )
                    return;
                const char * creature = std::strchr( value, ',' );
                const CombatArmies::Figure & enemy = scene.armies.figures[static_cast<size_t>( target )];
                const int32_t step = enemy.size + 1;
                const std::array<std::pair<int32_t, int32_t>, 4> offsets{ { { 0, step }, { 0, -step }, { -step, 0 }, { step, -step } } };
                size_t next = 0;
                for ( size_t i = 0; i < scene.armies.figures.size() && next < offsets.size(); ++i ) {
                    CombatArmies::Figure & other = scene.armies.figures[i];
                    if ( static_cast<int32_t>( i ) == target || other.side != enemy.side || !CombatTurns::alive( other ) )
                        continue;
                    other.row = enemy.row + offsets[next].first;
                    other.col = enemy.col + offsets[next].second;
                    if ( creature != nullptr ) {
                        other.stack.creature = std::atoi( creature + 1 );
                        CombatEffects::prepare( other );
                    }
                    ++next;
                }
                if ( std::atoi( value ) >= 2 )
                    for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                        CombatArmies::Figure & other = scene.armies.figures[i];
                        if ( static_cast<int32_t>( i ) != target && static_cast<int32_t>( i ) != acting && other.side != enemy.side && CombatMelee::fights( other ) ) {
                            other.row = enemy.row - enemy.size - 2;
                            other.col = enemy.col;
                            if ( creature != nullptr )
                                other.stack.creature = std::atoi( creature + 1 );
                            break;
                        }
                    }
                for ( const CombatArmies::Figure & other : scene.armies.figures )
                    std::cout << "  " << ( other.side == 0 ? "attacker" : "defender" ) << " slot " << other.slot << " (#" << other.stack.creature << ") at "
                              << other.row << "," << other.col << " size " << other.size << std::endl;
            };
            // H4_COMBAT_SHOOT=<enemy slot>: the first stack of the played side that can shoot shoots that enemy where it stands;
            // <shot>.flight.bmp with the missile halfway, <shot>.shot.bmp after.
            if ( const char * shootAt = std::getenv( "H4_COMBAT_SHOOT" ); shootAt != nullptr && acting >= 0 ) {
                for ( int32_t guard = 0; guard < 20 && acting >= 0; ++guard ) {
                    const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                    if ( !scene.armies.sides[static_cast<size_t>( figure.side )].computer && CombatMelee::canShoot( scene.armies, static_cast<size_t>( acting ) ) )
                        break;
                    endTurn( 0 );
                }
                int32_t target = -1;
                for ( size_t i = 0; acting >= 0 && i < scene.armies.figures.size(); ++i )
                    if ( scene.armies.figures[i].side != scene.armies.figures[static_cast<size_t>( acting )].side
                         && scene.armies.figures[i].slot == std::atoi( shootAt ) )
                        target = static_cast<int32_t>( i );
                if ( target >= 0 && CombatMelee::canShoot( scene.armies, static_cast<size_t>( acting ) ) ) {
                    // H4_COMBAT_TYPES=<shooter creature>,<target creature>, as for H4_COMBAT_ATTACK.
                    if ( const char * types = std::getenv( "H4_COMBAT_TYPES" ) ) {
                        int32_t mine = -1, theirs = -1;
                        std::sscanf( types, "%d,%d", &mine, &theirs );
                        if ( mine >= 0 )
                            scene.armies.figures[static_cast<size_t>( acting )].stack.creature = mine;
                        if ( theirs >= 0 )
                            scene.armies.figures[static_cast<size_t>( target )].stack.creature = theirs;
                        // K2: a target made a shooter can shoot back (its ranged flag and shots, as the battle's setup gives them).
                        CombatArmies::Figure & swapped = scene.armies.figures[static_cast<size_t>( target )];
                        if ( const Game::Town::CreatureInfo * creature = swapped.stack.hero ? nullptr : Game::Town::creatureInfoById( swapped.stack.creature ) ) {
                            swapped.stack.ranged = CombatMelee::hasAbility( swapped, "ranged" );
                            swapped.shots = swapped.stack.ranged ? creature->shots : 0;
                        }
                        CombatEffects::prepare( scene.armies.figures[static_cast<size_t>( acting )] );
                        CombatEffects::prepare( scene.armies.figures[static_cast<size_t>( target )] );
                    }
                    crowd( target );
                    // <shot>.aim.bmp: the shooter's turn, its panel (C8).
                    ground = scene.render( 0 );
                    draw( 0 );
                    engine4heroes::save( display, std::string( shot ) + ".aim.bmp" );
                    startShot( target, 0 );
                    uint32_t t = 0;
                    bool savedFlight = false;
                    int32_t inFlight = 0;
                    while ( exchange.update( scene.armies, t ) ) {
                        scene.missiles = exchange.missiles( scene.field, t );
                        if ( !scene.missiles.empty() && ++inFlight == 20 && !savedFlight ) {
                            savedFlight = true;
                            ground = scene.render( t );
                            draw( t );
                            engine4heroes::save( display, std::string( shot ) + ".flight.bmp" );
                            std::cout << "  the missile in flight at " << t << " ms: " << scene.missiles.size() << " sprites, at " << scene.missiles.front().x << "," << scene.missiles.front().y << " frame " << scene.missiles.front().frame << " of " << scene.missiles.front().model->frameCount() << std::endl;
                        }
                        // C10b: <shot>.impact.bmp - an area shot's boulder puff or fireball, 0.9 s after the missile appeared.
                        if ( inFlight == 45 && !scene.missiles.empty() ) {
                            ground = scene.render( t );
                            draw( t );
                            engine4heroes::save( display, std::string( shot ) + ".impact.bmp" );
                        }
                        t += 20;
                    }
                    scene.missiles.clear();
                    for ( size_t i = exchangeLogged; i < exchange.log().size(); ++i )
                        std::cout << "  " << exchange.log()[i] << std::endl;
                    spawnNumbers( exchange, t );
                    exchange = CombatMelee::Exchange{};
                    std::cout << "  the shot took " << t << " ms" << std::endl;
                    endTurn( t );
                    ground = scene.render( t );
                    draw( t );
                    engine4heroes::save( display, std::string( shot ) + ".shot.bmp" );
                }
            }
            // C16c: H4_COMBAT_LINE=1: the first enemy on a shot's line (FUN_0056FF60 / FUN_00570960) - an attacker stack with two defender
            // stacks lined up before it, and a friend in the way instead; the divisors printed (0: no shot).
            if ( std::getenv( "H4_COMBAT_LINE" ) != nullptr ) {
                // C16d: a stack on a tower shooting out over the walls, and shot at.
                for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                    if ( scene.armies.figures[i].raised )
                        for ( size_t e = 0; e < scene.armies.figures.size(); ++e )
                            if ( scene.armies.figures[e].side != scene.armies.figures[i].side && CombatMelee::fights( scene.armies.figures[e] ) ) {
                                std::cout << "Tower test: defender slot " << scene.armies.figures[i].slot << " shoots attacker slot " << scene.armies.figures[e].slot
                                          << ": divisor " << CombatMelee::shotDivisor( scene.armies, scene.obstacleList, i, e ) << ", shot at: "
                                          << CombatMelee::shotDivisor( scene.armies, scene.obstacleList, e, i ) << ", engaged "
                                          << CombatMelee::engaged( scene.armies, i ) << std::endl;
                                break;
                            }
                std::vector<size_t> mine, theirs;
                for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                    if ( CombatMelee::fights( scene.armies.figures[i] ) && !scene.armies.figures[i].stack.hero )
                        ( scene.armies.figures[i].side == 0 ? mine : theirs ).push_back( i );
                if ( mine.size() >= 2 && theirs.size() >= 2 ) {
                    CombatArmies::Armies probe = scene.armies;
                    for ( CombatArmies::Figure & f : probe.figures )
                        f.row = 70, f.col = 10 + f.slot * 5 + f.side * 36; // out of the way
                    CombatArmies::Figure & s = probe.figures[mine[0]];
                    CombatArmies::Figure & near = probe.figures[theirs[0]];
                    CombatArmies::Figure & far = probe.figures[theirs[1]];
                    s.row = 90, s.col = 60;
                    near.row = 76, near.col = 60;
                    far.row = 60, far.col = 60;
                    std::cout << "Line test: near " << CombatMelee::shotDivisor( probe, scene.obstacleList, mine[0], theirs[0] ) << ", far behind it "
                              << CombatMelee::shotDivisor( probe, scene.obstacleList, mine[0], theirs[1] );
                    near.row = 70, near.col = 92;
                    std::cout << ", far with the way clear " << CombatMelee::shotDivisor( probe, scene.obstacleList, mine[0], theirs[1] );
                    CombatArmies::Figure & friendly = probe.figures[mine[1]];
                    friendly.row = 76, friendly.col = 60;
                    std::cout << ", far past a friend " << CombatMelee::shotDivisor( probe, scene.obstacleList, mine[0], theirs[1] ) << std::endl;
                }
            }
            // C16b: H4_COMBAT_GATE=<blows>: the first stack of the played side that fights strikes the castle gate that many times (brought
            // before it for the check, a blow a turn); <shot>.gate<n>.bmp after each blow (the fall played out).
            if ( const char * gateTest = std::getenv( "H4_COMBAT_GATE" ); gateTest != nullptr && acting >= 0 && scene.gate.exists() ) {
                uint32_t t = 0;
                // The wall between an attacker just outside it and a defender just inside (FUN_00570350) and the blows' estimates both ways.
                {
                    int32_t a = -1, d = -1;
                    for ( size_t i = 0; i < scene.armies.figures.size(); ++i ) {
                        const CombatArmies::Figure & f = scene.armies.figures[i];
                        if ( f.side == 0 && a < 0 && !f.stack.hero && CombatMelee::fights( f ) )
                            a = static_cast<int32_t>( i );
                        if ( f.side == 1 && d < 0 && CombatMelee::fights( f ) )
                            d = static_cast<int32_t>( i );
                    }
                    if ( a >= 0 && d >= 0 ) {
                        CombatArmies::Armies probe = scene.armies;
                        CombatArmies::Figure & af = probe.figures[static_cast<size_t>( a )];
                        CombatArmies::Figure & df = probe.figures[static_cast<size_t>( d )];
                        af.row = scene.field.castle.row;
                        af.col = 30;
                        df.row = scene.field.castle.row - 3 - df.size;
                        df.col = 30;
                        const auto centreOf = []( const CombatArmies::Figure & f ) { return std::make_pair( f.positionX() + f.size * 8, f.positionY() + f.size * 8 ); };
                        const auto [ax, ay] = centreOf( af );
                        const auto [dx, dy] = centreOf( df );
                        const auto [aLow, aHigh] = CombatMelee::estimate( af, df );
                        const auto [dLow, dHigh] = CombatMelee::estimate( df, af );
                        std::cout << "Wall test: factor " << CombatSiege::wallFactor() << "; attacker in -> " << CombatSiege::wallBetween( ax, ay, dx, dy ) << " "
                                  << aLow << "-" << aHigh << ", defender out -> " << CombatSiege::wallBetween( dx, dy, ax, ay ) << " " << dLow << "-" << dHigh << std::endl;
                        // C16c: the walls on a shot's line (FUN_0056FF60) as the defender stands deeper inside - into the castle at it, out of it.
                        for ( int32_t depth = 0; depth <= 10; depth += 2 ) {
                            af.row = scene.field.castle.row + 4;
                            df.row = scene.field.castle.front - 1 - df.size - depth;
                            const auto [ax2, ay2] = centreOf( af );
                            const auto [dx2, dy2] = centreOf( df );
                            std::cout << "Shot test: defender " << depth << " cells behind the wall: in " << CombatMelee::wallState( probe, static_cast<size_t>( a ), dx2, dy2, d )
                                      << ", out " << CombatMelee::wallState( probe, static_cast<size_t>( d ), ax2, ay2, a ) << ", divisor in "
                                      << CombatMelee::shotDivisor( probe, scene.obstacleList, static_cast<size_t>( a ), static_cast<size_t>( d ) ) << std::endl;
                        }
                        df.row = 64; // the same two side by side in the open, no wall
                        af.row = df.row + df.size + 1;
                        const auto [fLow, fHigh] = CombatMelee::estimate( af, df );
                        const auto [gLow, gHigh] = CombatMelee::estimate( df, af );
                        std::cout << "Wall test: without the wall " << fLow << "-" << fHigh << " and " << gLow << "-" << gHigh << std::endl;
                    }
                }
                for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                    if ( scene.armies.figures[i].side == 0 && CombatTurns::alive( scene.armies.figures[i] ) && !CombatTurns::flies( scene.armies.figures[i] ) ) {
                        const CombatTurns::Reach before = CombatTurns::search( scene.armies, i, scene.obstacleList );
                        int32_t inside = 0;
                        for ( int32_t r = 0; r < scene.field.castle.row - 4; ++r )
                            for ( int32_t c = 0; c < 102; ++c )
                                inside += before.reachableLater( r, c ) ? 1 : 0;
                        std::cout << "Gate test: before, attacker slot " << scene.armies.figures[i].slot << " reaches " << inside << " places inside the walls" << std::endl;
                        break;
                    }
                for ( int32_t blow = 1; blow <= std::atoi( gateTest ) && !scene.gate.destroyed(); ++blow ) {
                    for ( int32_t guard = 0; guard < 40 && acting >= 0; ++guard ) {
                        const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                        if ( !scene.armies.sides[static_cast<size_t>( figure.side )].computer && CombatMelee::fights( figure ) )
                            break;
                        endTurn( t );
                    }
                    if ( acting < 0 )
                        break;
                    CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                    const auto [cx, cy] = gateCentre();
                    self.row = cx / 16 + 4;
                    self.col = cy / 16 - ( self.size - 1 ) / 2;
                    scene.reach = CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList );
                    const std::vector<CombatMelee::Place> places
                        = CombatMelee::gatePlaces( scene.armies, scene.reach, scene.obstacleList[static_cast<size_t>( scene.gate.obstacle )] );
                    const CombatMelee::Place * chosen = places.empty() ? nullptr : &places.front();
                    for ( const CombatMelee::Place & place : places )
                        if ( place.cost < chosen->cost )
                            chosen = &place;
                    std::cout << "Gate test blow " << blow << ": " << places.size() << " places" << std::endl;
                    if ( chosen == nullptr )
                        break;
                    self.row = chosen->row;
                    self.col = chosen->col;
                    startGateBlow( chosen->angle, t );
                    while ( exchange.update( scene.armies, t ) ) {
                        if ( gateBlowDamage >= 0 && t >= exchange.swingKey() )
                            landGateBlow( t );
                        t += 20;
                    }
                    finishExchange( t );
                    while ( scene.gate.mode != 0 ) {
                        const AdvObject::Model * art = CombatObstacles::objectModel( scene.obstacleList[static_cast<size_t>( scene.gate.obstacle )].resource );
                        CombatSiege::animateGate( scene.gate, scene.gateFrames, CombatTurns::frameMs( art != nullptr && art->animationSpeed > 0 ? art->animationSpeed : 10 ), t );
                        showGate( false );
                        t += 20;
                    }
                    ground = scene.render( t );
                    draw( t );
                    engine4heroes::save( display, std::string( shot ) + ".gate" + std::to_string( blow ) + ".bmp" );
                }
                std::cout << "Gate test: " << scene.gate.damage << " of " << scene.gate.hitPoints << " damage, " << ( scene.gate.destroyed() ? "destroyed" : "standing" )
                          << std::endl;
                // The others stood before the gate for their blows: back to the attacker's ground for the check.
                for ( size_t k = 0, moved = 0; k < scene.armies.figures.size(); ++k )
                    if ( scene.armies.figures[k].side == 0 && k != static_cast<size_t>( std::max( acting, 0 ) ) ) {
                        scene.armies.figures[k].row = 80;
                        scene.armies.figures[k].col = 45 + static_cast<int32_t>( moved++ ) * 9;
                    }
                CombatTurns::Reach through;
                for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                    if ( scene.armies.figures[i].side == 0 && CombatTurns::alive( scene.armies.figures[i] ) && !CombatTurns::flies( scene.armies.figures[i] ) ) {
                        through = CombatTurns::search( scene.armies, i, scene.obstacleList );
                        int32_t inside = 0;
                        for ( int32_t r = 0; r < scene.field.castle.row - 4; ++r )
                            for ( int32_t c = 0; c < 102; ++c )
                                inside += through.reachableLater( r, c ) ? 1 : 0;
                        std::cout << "  attacker slot " << scene.armies.figures[i].slot << " reaches " << inside << " places inside the walls" << std::endl;
                        break;
                    }
            }
            // H4_COMBAT_ATTACK=<enemy slot>[,<angle>[,<count>]]: the first stack of the played side that fights strikes that
            // enemy - brought in front of it for the check - from the place nearest the angle (12g); the screen is
            // saved as <shot>.strike.bmp at the blow's key frame and <shot>.struck.bmp after the exchange.
            if ( const char * attack = std::getenv( "H4_COMBAT_ATTACK" ); attack != nullptr && acting >= 0 ) {
                for ( int32_t guard = 0; guard < 20 && acting >= 0; ++guard ) {
                    const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                    if ( !scene.armies.sides[static_cast<size_t>( figure.side )].computer && CombatMelee::fights( figure ) )
                        break;
                    endTurn( 0 );
                }
                const char * comma = std::strchr( attack, ',' );
                const int32_t wantedAngle = comma != nullptr ? std::atoi( comma + 1 ) : -1;
                int32_t target = -1;
                if ( acting >= 0 ) {
                    const CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                    for ( size_t i = 0; i < scene.armies.figures.size(); ++i )
                        if ( scene.armies.figures[i].side != self.side && scene.armies.figures[i].slot == std::atoi( attack ) )
                            target = static_cast<int32_t>( i );
                }
                if ( target >= 0 ) {
                    CombatArmies::Figure & self = scene.armies.figures[static_cast<size_t>( acting )];
                    CombatArmies::Figure & enemy = scene.armies.figures[static_cast<size_t>( target )];
                    enemy.row = self.row - enemy.size - 6;
                    enemy.col = self.col + 2;
                    // H4_COMBAT_TYPES=<attacker creature>,<target creature> gives the two stacks those creatures' numbers and abilities
                    // (their figures stay) - C10a's checks.
                    if ( const char * types = std::getenv( "H4_COMBAT_TYPES" ) ) {
                        int32_t mine = -1, theirs = -1;
                        std::sscanf( types, "%d,%d", &mine, &theirs );
                        if ( mine >= 0 )
                            self.stack.creature = mine;
                        if ( theirs >= 0 )
                            enemy.stack.creature = theirs;
                        CombatEffects::prepare( self );
                        CombatEffects::prepare( enemy );
                    }
                    // A third number sets the enemy's count, as if it began the battle with it (to see a stack die).
                    if ( const char * third = comma != nullptr ? std::strchr( comma + 1, ',' ) : nullptr )
                        enemy.stack.count = enemy.startCount = std::max( 1, std::atoi( third + 1 ) );
                    crowd( target );
                    scene.reach =CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList );
                    const std::vector<CombatMelee::Place> places = CombatMelee::places( scene.armies, scene.reach, static_cast<size_t>( target ) );
                    const CombatMelee::Place * chosen = places.empty() ? nullptr : &places.front();
                    for ( const CombatMelee::Place & place : places ) {
                        std::cout << "  place " << place.row << "," << place.col << " angle " << place.angle << " (" << CombatMelee::cursorDirection( place.angle )
                                  << ") distance " << place.distance << " cost " << place.cost << std::endl;
                        if ( wantedAngle >= 0 && std::abs( place.angle - wantedAngle ) < std::abs( chosen->angle - wantedAngle ) )
                            chosen = &place;
                    }
                    const auto [low, high] = CombatMelee::estimate( self, enemy );
                    std::cout << "Attack on defender slot " << enemy.slot << " (" << places.size() << " places, damage " << low << "-" << high << ")" << std::endl;
                    if ( chosen != nullptr ) {
                        uint32_t t = 0;
                        std::vector<CombatTurns::Cell> path = scene.reach.path( chosen->row, chosen->col );
                        attackMoved = static_cast<int32_t>( chosen->cost );
                        std::cout << "  walks " << chosen->cost << " movement points" << std::endl;
                        if ( path.size() > 1 ) {
                            CombatEffects::release( scene.armies, static_cast<size_t>( acting ) ); // C10f: a mantis that moves lets go
                            walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), 0 );
                            while ( walk.update( scene.armies, t ) )
                                t += 20;
                            walk = CombatTurns::Walk{};
                        }
                        startExchange( target, t );
                        bool savedStrike = false;
                        bool savedEffect = false;
                        uint32_t from = t;
                        while ( exchange.update( scene.armies, t ) ) {
                            const CombatArmies::Figure & victim = scene.armies.figures[static_cast<size_t>( target )];
                            if ( !savedStrike && ( victim.action == "flinch" || victim.action == "die" || victim.action == "block" ) ) {
                                savedStrike = true;
                                ground = scene.render( t );
                                draw( t );
                                engine4heroes::save( display, std::string( shot ) + ".strike.bmp" );
                                std::cout << "  the blow lands after " << t - from << " ms" << std::endl;
                            }
                            // C10c: <shot>.effect.bmp while an effect's message shows ("Inflict Stun", ...).
                            int32_t messageFigure = -1;
                            std::string messageKey;
                            if ( !savedEffect && exchange.message( t, messageFigure, messageKey ) && messageKey.rfind( "cause_effect:", 0 ) == 0 ) {
                                savedEffect = true;
                                ground = scene.render( t );
                                draw( t );
                                engine4heroes::save( display, std::string( shot ) + ".effect.bmp" );
                                std::cout << "  the panel shows \"" << actionText( messageKey ) << "\"" << std::endl;
                            }
                            t += 20;
                        }
                        std::cout << "  the exchange took " << t - from << " ms" << std::endl;
                        // As the battle screen does: a Fear victim's flight (C10f), Strike and Return, then the next stack.
                        finishExchange( t );
                        while ( walk.active() ) {
                            if ( !walk.update( scene.armies, t ) ) {
                                walk = CombatTurns::Walk{};
                                if ( fleeWalk ) {
                                    fleeWalk = false;
                                    ground = scene.render( t );
                                    draw( t );
                                    engine4heroes::save( display, std::string( shot ) + ".fled.bmp" );
                                    afterBlows( t );
                                }
                                else
                                    endTurn( t );
                            }
                            t += 20;
                        }
                        ground = scene.render( t );
                        draw( t );
                        engine4heroes::save( display, std::string( shot ) + ".struck.bmp" );
                    }
                }
            }
            // C10c: H4_COMBAT_TURNS=<n> plays n more turns - an exchange under way (a turn's poison) runs to its end, every stack
            // passes its turn; <shot>.turns.bmp after.
            if ( const char * turns = std::getenv( "H4_COMBAT_TURNS" ) ) {
                uint32_t t = 100000;
                for ( int32_t i = 0, guard = 0; i < std::atoi( turns ) && acting >= 0 && guard < 200; ++guard ) {
                    if ( exchange.active() ) {
                        while ( exchange.update( scene.armies, t ) )
                            t += 20;
                        finishExchange( t );
                        continue;
                    }
                    ++i;
                    endTurn( t );
                    t += 20;
                }
                for ( const CombatArmies::Figure & figure : scene.armies.figures ) {
                    std::cout << "  " << ( figure.side == 0 ? "attacker" : "defender" ) << " slot " << figure.slot << ": " << figure.stack.count << " left, poison "
                              << figure.poison << ", speed " << CombatEffects::speed( figure ) << ", movement " << CombatEffects::movement( figure ) << ", morale "
                              << CombatTurns::morale( figure ) << ", luck " << CombatTurns::luck( figure ) << ", side " << figure.side << ", effects";
                    for ( const CombatArmies::Figure::SpellEffect & effect : figure.effects )
                        std::cout << " " << Game::Spells::info( effect.spell ).name << "(" << effect.turns << ")";
                    std::cout << std::endl;
                }
                ground = scene.render( t );
                draw( t );
                engine4heroes::save( display, std::string( shot ) + ".turns.bmp" );
            }
            Cursor::Get().SetThemes( Cursor::POINTER, true );
            return CombatOutcome::LEFT;
        }

        bool wasHeld = false;
        bool rightWasHeld = false;
        uint32_t restingSince = 0;
        uint32_t restingShown = UINT32_MAX;
        std::string shownPanel;
        engine4heroes::Point lastMouse = events.getMouseCursorPos();
        while ( events.HandleEvents( true, true ) ) {
            const uint32_t now = clock();
            bool changed = false;
            if ( castingSpell < 0 ) { // S5: a dropped spell drops its second pick
                spellStage = 0;
                stageTarget = -1;
            }
            // Retreat, Surrender and Options (and their hot keys R, S, O): their questions and dialog (C8b, COMBAT.md 15). A
            // battle left by Retreat or Surrender ends with that outcome; what it costs comes with C12.
            std::string action;
            for ( const char * marker : { "retreat", "surrender", "combat_options" } )
                if ( const PanelButton * b = buttonAt( marker ); b != nullptr && events.MouseClickLeft( b->area ) ) {
                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                    action = marker;
                }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_R ) )
                action = "retreat";
            else if ( events.isKeyPressed( engine4heroes::Key::KEY_S ) )
                action = "surrender";
            else if ( events.isKeyPressed( engine4heroes::Key::KEY_O ) )
                action = "combat_options";
            if ( !action.empty() ) {
                draw( now );
                display.render();
                Cursor::Get().SetThemes( Cursor::POINTER, true );
                shownCursor.clear();
                if ( action == "retreat" && askRetreat() )
                {
                    const ResultInfo ended{ 1, scene.armies.sides[0].retreatTown };
                    showCombatResults( scene.armies, 1, &ended );
                    return finish( CombatOutcome::RETREATED );
                }
                if ( action == "surrender" && askSurrender() )
                {
                    const ResultInfo ended{ 2, scene.armies.sides[0].retreatTown };
                    showCombatResults( scene.armies, 1, &ended );
                    return finish( CombatOutcome::SURRENDERED );
                }
                if ( action == "combat_options" && Game::showCombatOptionsDialog( combatOptions ) ) {
                    scene.showShading = combatOptions.movementShadow;
                    scene.showGrid = combatOptions.grid;
                }
                changed = true;
            }
            const bool playersTurn = acting >= 0 && !walk.active() && scene.reach.figure >= 0;
            std::string pressed;
            for ( const PanelButton & b : layout.buttons ) {
                if ( !events.MouseClickLeft( b.area ) || ( b.marker == "cast_spell" && !castButtonShown() ) )
                    continue;
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                pressed = b.marker;
            }
            // The hot keys (strings.text "<action>.hot_keys"): W wait, D defend; G the grid (combat_grid_toggle), F10 the
            // movement shadow (table.interface "show_movement_grid").
            if ( events.isKeyPressed( engine4heroes::Key::KEY_W ) )
                pressed = "wait";
            else if ( events.isKeyPressed( engine4heroes::Key::KEY_D ) )
                pressed = "defend";
            // C10d: a berserk stack (the ability or the Berserk spell) is the computer's in heroes4.exe (FUN_005737E0) and never waits;
            // 🟡 until the battle AI (C13) the player still moves it, but it cannot wait.
            const bool berserk = acting >= 0
                                 && ( CombatMelee::hasAbility( scene.armies.figures[static_cast<size_t>( acting )], "berserk" )
                                      || scene.armies.figures[static_cast<size_t>( acting )].hasEffect( CombatEffects::BERSERK ) );
            // S1 (COMBAT_SPELLS_PLAN.md, COMBAT.md 28): Cast Spell (FUN_0062EA10 -> FUN_00572800): the hero's spell book on the Combat Spells; the spell picked is asked for a
            // target (the button turns into Cancel Spell); Cancel Spell, or Escape, drops it.
            if ( pressed == "cast_spell" || ( castingSpell >= 0 && events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) ) {
                if ( castingSpell >= 0 ) {
                    castingSpell = -1;
                    shownCursor.clear();
                    changed = true;
                }
                else if ( playersTurn && acting >= 0 && !castThisTurn && scene.armies.figures[static_cast<size_t>( acting )].side == 0
                          && ( scene.armies.figures[static_cast<size_t>( acting )].stack.hero || creatureCaster( scene.armies.figures[static_cast<size_t>( acting )] ) ) ) {
                    // S7: a creature that casts (FUN_00565D30's Cast Spell with spell points, FUN_0063DD70 its spells) opens its own book; its spells' powers
                    // are refreshed for its count now (FUN_0063DD90).
                    refreshCreatureSpells( scene.armies.figures[static_cast<size_t>( acting )] );
                    const CombatArmies::Figure & caster = scene.armies.figures[static_cast<size_t>( acting )];
                    const int32_t points = caster.stack.hero ? caster.stack.spellPoints : caster.spellPoints;
                    Game::SpellBookView book;
                    book.startFilter = 6; // the Combat Spells
                    book.spellPoints = points;
                    book.maxSpellPoints = caster.stack.hero ? caster.stack.maxSpellPoints : creatureMaxSpellPoints( caster );
                    book.title = []( const std::string & item ) { return Game::interfaceHelpTexts( "spellbook", item ).first; };
                    for ( const auto & [spell, power] : caster.stack.spells ) {
                        const Game::Spells::Info & info = Game::Spells::info( spell );
                        Game::SpellBookSpell entry;
                        entry.spell = spell;
                        entry.cost = combatCost( caster, spell ); // S4c: Mana Flare, Power Drain, Magic Leech
                        std::string line = info.spellBookText;
                        // FUN_00739CB0: a summon's "%capitalize_spell_name\n%creatures" - the name, then the count and the creature.
                        for ( const char * token : { "%capitalize_spell_name", "%Spell_Name", "%Spell_name", "%spell_name" } )
                            line = replaceAll( line, token, info.name );
                        line = replaceAll( line, "%creatures", Game::Town::summonedCreaturesText( spell, power ) );
                        line = replaceAll( line, "%power", std::to_string( power ) );
                        entry.line = line;
                        entry.castable = castableSpell( spell ) && entry.cost <= points;
                        book.spells.push_back( std::move( entry ) );
                    }
                    // L3, FUN_0086A3B0 -> FUN_0086D9F0: then the backpack's potions whose spell is a combat one, one entry a spell with their
                    // count ("1 potion" / "<n> potions"), castable without points (FUN_0086E5F0: the cost 0 against the charges).
                    for ( const auto & [artifact, spell] : caster.stack.potions ) {
                        if ( !Game::Spells::info( spell ).combat )
                            continue;
                        const auto same = std::find_if( book.spells.begin(), book.spells.end(), [spell = spell]( const Game::SpellBookSpell & s ) { return s.potions > 0 && s.spell == spell; } );
                        if ( same != book.spells.end() ) {
                            ++same->potions;
                            continue;
                        }
                        Game::SpellBookSpell entry;
                        entry.spell = spell;
                        entry.artifact = artifact;
                        entry.potions = 1;
                        entry.line = Game::Spells::info( spell ).name;
                        entry.castable = castableSpell( spell );
                        book.spells.push_back( std::move( entry ) );
                    }
                    // I6, FUN_0086D9F0: and each worn wand or casting staff, its spell at its table cost against the item's points (FUN_0086E5F0:
                    // greyed out when the points fall short).
                    std::vector<int32_t> entryCharges( book.spells.size(), -1 );
                    for ( size_t c = 0; c < caster.stack.charges.size(); ++c ) {
                        const Game::CombatArmy::Stack::Charges & wand = caster.stack.charges[c];
                        const Game::Spells::Info & info = Game::Spells::info( wand.spell );
                        if ( !info.combat )
                            continue;
                        Game::SpellBookSpell entry;
                        entry.spell = wand.spell;
                        entry.artifact = wand.artifact;
                        entry.cost = info.cost;
                        entry.line = info.name;
                        entry.castable = castableSpell( wand.spell ) && wand.points >= info.cost;
                        book.spells.push_back( std::move( entry ) );
                        entryCharges.push_back( static_cast<int32_t>( c ) );
                    }
                    draw( now );
                    display.render();
                    Cursor::Get().SetThemes( Cursor::POINTER, true );
                    const int32_t spell = Game::showSpellBook( book );
                    castingPotion = book.picked >= 0 && book.spells[static_cast<size_t>( book.picked )].potions > 0;
                    castingCharges = book.picked >= 0 && static_cast<size_t>( book.picked ) < entryCharges.size() ? entryCharges[static_cast<size_t>( book.picked )] : -1;
                    shownCursor.clear();
                    if ( spell >= 0 && armySpell( spell ) ) {
                        // S4: an army spell has no target to aim; it is cast at once. S6: when it can go off (t_mass_spell +0xC: a stack it may go on,
                        // Sanctuary's timeout) the caster's animation plays first; else its refusal at once.
                        const int32_t single = massSingle( spell ) >= 0 ? massSingle( spell ) : spell;
                        bool any = false;
                        for ( size_t i = 0; i < scene.armies.figures.size() && !any; ++i )
                            any = spellTargetCheck( single, i, false ).first && !( spell == CombatEffects::LIFE_DRAIN && static_cast<int32_t>( i ) == acting );
                        const bool timedOut = spell == CombatEffects::SANCTUARY && round <= sanctuaryUntil[static_cast<size_t>( caster.side )];
                        castingSpell = spell;
                        if ( !any || timedOut )
                            castArmySpell( now );
                        else {
                            castingSpell = -1;
                            beginCast( -1, -1, [&, spell]( const uint32_t t ) {
                                castingSpell = spell;
                                castArmySpell( t );
                            }, now );
                        }
                    }
                    else if ( spell >= 0 && summonSpell( spell ) ) {
                        // S5a: a summon has no target either. S6: the caster's animation first; no room for it - nothing spent, the turn goes on.
                        beginCast( -1, -1, [&, spell]( const uint32_t t ) {
                            castingSpell = spell;
                            if ( !castSummon( t ) && acting >= 0 ) {
                                castThisTurn = false;
                                if ( castPlay.figure >= 0 )
                                    castPlay.endTurnWaiting = false;
                                scene.reach = CombatTurns::search( scene.armies, static_cast<size_t>( acting ), scene.obstacleList );
                            }
                        }, now );
                    }
                    else if ( spell >= 0 ) {
                        castingSpell = spell;
                        std::cout << "  casting " << Game::Spells::info( spell ).name << ": a target?" << std::endl;
                    }
                    changed = true;
                }
            }
            if ( pressed == "auto_attack" ) {
                // C14a: the toggle; switched on in the player's turn, the computer takes the turn at once.
                autoCombat = !autoCombat;
                std::cout << "  Auto Combat " << ( autoCombat ? "on" : "off" ) << std::endl;
                if ( autoCombat && playersTurn && !walk.active() && !exchange.active() ) {
                    scene.reach = CombatTurns::Reach{};
                    autoTurn( now );
                }
                changed = true;
            }
            if ( playersTurn && pressed == "wait" && !scene.armies.figures[static_cast<size_t>( acting )].waited && !berserk ) {
                // FUN_00572EA0: "Wait" on the panel, the stack goes to the end of the round (its key negated).
                std::cout << "  waits" << std::endl;
                postMessage( acting, "combat_action.wait", now );
                scene.armies.figures[static_cast<size_t>( acting )].waited = true;
                startTurn( now );
                changed = true;
            }
            else if ( playersTurn && pressed == "defend" ) {
                // FUN_00572CA0: "Defend" on the panel; +0xA38 set - its defense x 1.25 until its next turn - and the turn ends.
                std::cout << "  defends" << std::endl;
                postMessage( acting, "combat_action.defend", now );
                scene.armies.figures[static_cast<size_t>( acting )].defending = true;
                endTurn( now );
                changed = true;
            }
            else if ( playersTurn && pressed == "melee" ) {
                // C8d, FUN_00565D30: the mode menu - Cast Spell with spell points (🟡 none until C15), Melee, Move, Ranged when the
                // stack can shoot now, Strike and Return with the ability; the choice becomes its mode (FUN_005657B0).
                CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                std::vector<std::pair<int32_t, std::string>> choices{ { 2, Game::Town::stringsText( "melee.combat" ) },
                                                                      { 4, Game::Town::stringsText( "move.combat" ) } };
                if ( CombatMelee::canShoot( scene.armies, static_cast<size_t>( acting ) ) )
                    choices.emplace_back( 0, Game::Town::stringsText( "ranged.combat" ) );
                const auto & abilities = Game::creatureAbilityKeywords( figure.stack.creature );
                if ( !figure.stack.hero && std::any_of( abilities.begin(), abilities.end(), []( const char * a ) { return std::string( a ) == "strike_and_return"; } ) )
                    choices.emplace_back( 1, Game::Town::stringsText( "strike_and_return.misc" ) );
                std::vector<std::string> labels;
                for ( const auto & [mode, label] : choices )
                    labels.push_back( label );
                draw( now );
                display.render();
                const PanelButton * modeButton = buttonAt( "melee" );
                const int32_t chosen = showScrollMenu( labels, modeButton != nullptr ? modeButton->area : engine4heroes::Rect{ 0, 0, 0, 0 } );
                if ( chosen >= 0 ) {
                    figure.mode = choices[static_cast<size_t>( chosen )].first;
                    std::cout << "  mode " << figure.mode << " (" << labels[static_cast<size_t>( chosen )] << ")" << std::endl;
                    attackPlacesFor = -1;
                }
                shownCursor.clear();
                changed = true;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_F ) ) {
                enemyFrozen = !enemyFrozen;
                std::cout << "  enemy " << ( enemyFrozen ? "frozen" : "unfrozen" ) << std::endl;
                if ( acting >= 0 )
                    postMessage( acting, enemyFrozen ? "=Enemy frozen" : "=Enemy unfrozen", now );
                changed = true;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_G ) ) {
                scene.showGrid = !scene.showGrid;
                combatOptions.grid = scene.showGrid;
                changed = true;
            }
            if ( events.isKeyPressed( engine4heroes::Key::KEY_F10 ) ) {
                scene.showShading = !scene.showShading;
                combatOptions.movementShadow = scene.showShading;
                changed = true;
            }

            // A click on an enemy it can strike: the stack walks to the place the cursor shows and strikes (C6).
            // A click on a place the stack can reach: it walks there.
            // S1: the target of the spell being cast - a stack the spell can be put on; the effect, the spell points, the turn over.
            if ( castingSpell >= 0 && acting >= 0 && !walk.active() && !exchange.active() && events.MouseClickLeft( layout.battlefield ) ) {
                // S4b: an area spell goes off where it is aimed when the blast takes an enemy (FUN_00717DD0 / FUN_00715820).
                const int32_t picked = aimsAtPoint( castingSpell ) || castingSpell == 14 ? -1 : stackAt( events.getMouseCursorPos() );
                if ( castingSpell == 0x7B || castingSpell == 0x8E ) {
                    // S4e: Quicksand / Smoke at the cell.
                    if ( castPatch( castingSpell, rawCell( events.getMouseCursorPos() ), now ) ) {
                        shownCursor.clear();
                        changed = true;
                    }
                }
                else if ( stagedSpell( castingSpell ) ) {
                    // S5: Teleport / Displacement / Sacrifice - the stack, then where it goes (or who gets its life).
                    if ( stageClick( events.getMouseCursorPos(), now ) ) {
                        shownCursor.clear();
                        changed = true;
                    }
                }
                else if ( castingSpell == 14 ) {
                    // S4d (FUN_00867900 -> FUN_00867720): Sparks - the caster walks to the place, then sprays; already there, at once.
                    int32_t sparked = -1;
                    std::string refusal;
                    if ( const CombatMelee::Place * place = sparksPlace( events.getMouseCursorPos(), sparked, refusal ) ) {
                        std::vector<CombatTurns::Cell> path = scene.reach.path( place->row, place->col );
                        const int32_t angle = place->angle;
                        std::cout << "  Sparks: walks " << ( path.size() > 0 ? path.size() - 1 : 0 ) << " steps to " << place->row << "," << place->col << std::endl;
                        if ( path.size() > 1 ) {
                            CombatEffects::release( scene.armies, static_cast<size_t>( acting ) );
                            walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), now );
                            scene.reach = CombatTurns::Reach{};
                            sparksAngle = angle;
                            castingSpell = -1;
                        }
                        else
                            startSparks( angle, now );
                        shownCursor.clear();
                        changed = true;
                    }
                }
                else if ( aimsAtPoint( castingSpell ) ) {
                    if ( startBlast( spellAim( castingSpell, events.getMouseCursorPos() ), now ) ) {
                        shownCursor.clear();
                        changed = true;
                    }
                }
                else if ( picked >= 0 && spellTargetValid( castingSpell, static_cast<size_t>( picked ) ) ) {
                    startSpellOn( picked, now );
                    shownCursor.clear();
                    changed = true;
                }
            }
            if ( playersTurn && castingSpell < 0 && events.MouseClickLeft( layout.battlefield ) ) {
                const CombatTurns::Cell place = hoveredPlace( events.getMouseCursorPos() );
                const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( acting )];
                int32_t target = -1;
                if ( const int32_t shot = shotTarget( events.getMouseCursorPos() ); shot >= 0 ) {
                    startShot( shot, now );
                    changed = true;
                }
                else if ( const CombatMelee::Place * strike = attackPlace( events.getMouseCursorPos(), target );
                          strike != nullptr && scene.reach.turnsTo( strike->row, strike->col ) > 1 ) {
                    // COMBAT.md 10i: a place it reaches in a later turn - this turn it goes as far along the way as it can (🟡 inferred
                    // from the turn count on the cursor; the click's action not followed).
                    std::vector<CombatTurns::Cell> path = scene.reach.thisTurn( strike->row, strike->col );
                    std::cout << "  heads for defender slot " << scene.armies.figures[static_cast<size_t>( target )].slot << " ("
                              << scene.reach.turnsTo( strike->row, strike->col ) << " turns), " << ( path.size() > 0 ? path.size() - 1 : 0 ) << " steps now"
                              << std::endl;
                    if ( path.size() > 1 ) {
                        CombatEffects::release( scene.armies, static_cast<size_t>( acting ) );
                        walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), now );
                        scene.reach = CombatTurns::Reach{};
                        changed = true;
                    }
                }
                else if ( strike != nullptr ) {
                    attackMoved = static_cast<int32_t>( scene.reach.cost[static_cast<size_t>( CombatTurns::cellIndex( strike->row, strike->col ) )] );
                    attackStart = { figure.row, figure.col };
                    std::vector<CombatTurns::Cell> path = scene.reach.path( strike->row, strike->col );
                    std::cout << "  attacks defender slot " << scene.armies.figures[static_cast<size_t>( target )].slot << " from " << strike->row << ","
                              << strike->col << " (" << CombatMelee::cursorDirection( strike->angle ) << ", " << ( path.size() > 0 ? path.size() - 1 : 0 )
                              << " steps)" << std::endl;
                    if ( path.size() > 1 ) {
                        CombatEffects::release( scene.armies, static_cast<size_t>( acting ) ); // C10f: a mantis that moves lets go
                        walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), now );
                        scene.reach = CombatTurns::Reach{};
                        attackTarget = target;
                    }
                    else {
                        startExchange( target, now );
                    }
                    changed = true;
                }
                else if ( const CombatMelee::Place * blow = gatePlace( events.getMouseCursorPos() ) ) {
                    // C16b: the gate - walk up (as far as this turn goes when it is further) and strike it.
                    const bool later = scene.reach.turnsTo( blow->row, blow->col ) > 1;
                    attackMoved = static_cast<int32_t>( scene.reach.cost[static_cast<size_t>( CombatTurns::cellIndex( blow->row, blow->col ) )] );
                    attackStart = { figure.row, figure.col };
                    std::vector<CombatTurns::Cell> path = later ? scene.reach.thisTurn( blow->row, blow->col ) : scene.reach.path( blow->row, blow->col );
                    std::cout << "  " << ( later ? "heads for" : "attacks" ) << " the gate from " << blow->row << "," << blow->col << " ("
                              << CombatMelee::cursorDirection( blow->angle ) << ", " << ( path.size() > 0 ? path.size() - 1 : 0 ) << " steps)" << std::endl;
                    gateAttackAngle = blow->angle;
                    if ( path.size() > 1 ) {
                        CombatEffects::release( scene.armies, static_cast<size_t>( acting ) );
                        walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), now );
                        scene.reach = CombatTurns::Reach{};
                        gateAttack = !later;
                    }
                    else if ( !later )
                        startGateBlow( gateAttackAngle, now );
                    changed = true;
                }
                else if ( place.first >= 0 && hovered < 0 && ( place.first != figure.row || place.second != figure.col ) ) {
                    // 10i: a place reached in a later turn - as far along the way as it gets this turn.
                    std::vector<CombatTurns::Cell> path = scene.reach.thisTurn( place.first, place.second );
                    if ( path.size() > 1 ) {
                        std::cout << "  moves to " << place.first << "," << place.second << " (" << path.size() - 1 << " steps, cost "
                                  << scene.reach.cost[static_cast<size_t>( CombatTurns::cellIndex( place.first, place.second ) )] << ")" << std::endl;
                        CombatEffects::release( scene.armies, static_cast<size_t>( acting ) ); // C10f: a mantis that moves lets go
                        walk = CombatTurns::Walk( scene.armies, static_cast<size_t>( acting ), std::move( path ), now );
                        scene.reach = CombatTurns::Reach{};
                        changed = true;
                    }
                }
            }
            // C16b (COMBAT.md 30h), FUN_0056BC30: a defender whose way crosses the closed gate waits while it opens (FUN_00577BA0: its open
            // sound, a frame a tick); FUN_005C06B0 plays the gate's opening, closing or fall.
            bool gateHolds = false;
            if ( walk.active() && scene.gate.exists() && !CombatSiege::gateOpen( scene.gate, scene.gateFrames ) ) {
                const CombatArmies::Figure & walker = scene.armies.figures[static_cast<size_t>( walk.figure() )];
                if ( walker.side == 1
                     && std::any_of( walk.path().begin(), walk.path().end(), [&]( const CombatTurns::Cell & cell ) { return onGate( cell.first, cell.second, walker.size ); } ) ) {
                    if ( scene.gate.mode != 1 ) {
                        scene.gate.mode = 1;
                        scene.gate.fromFrame = scene.gate.frame;
                        scene.gate.modeStart = now;
                        AudioManager::playSoundResource( CombatSiege::gateSound( scene.gate, "open" ) );
                        std::cout << "  the gate opens" << std::endl;
                    }
                    walk.restart( now );
                    gateHolds = true;
                }
            }
            if ( scene.gate.exists() && scene.gate.mode != 0 ) {
                const AdvObject::Model * art = CombatObstacles::objectModel( scene.obstacleList[static_cast<size_t>( scene.gate.obstacle )].resource );
                const int32_t fps = art != nullptr && art->animationSpeed > 0 ? art->animationSpeed : 10;
                CombatSiege::animateGate( scene.gate, scene.gateFrames, CombatTurns::frameMs( fps ), now );
                showGate( false );
                if ( gateHolds && CombatSiege::gateOpen( scene.gate, scene.gateFrames ) )
                    walk.restart( now ); // open: the walk begins
                changed = true;
            }
            if ( walk.active() && !gateHolds ) {
                if ( !walk.update( scene.armies, now ) ) {
                    walk = CombatTurns::Walk{};
                    // FUN_007DD8D0 -> FUN_00577C30: the walk over, an open gate with no one in it closes.
                    if ( scene.gate.exists() && !scene.gate.destroyed() && scene.gate.frame > 0 && scene.gate.mode != 2
                         && std::none_of( scene.armies.figures.begin(), scene.armies.figures.end(), [&]( const CombatArmies::Figure & figure ) {
                                return CombatTurns::alive( figure ) && onGate( figure.row, figure.col, figure.size );
                            } ) ) {
                        scene.gate.mode = 2;
                        scene.gate.fromFrame = scene.gate.frame;
                        scene.gate.modeStart = now;
                        std::cout << "  the gate closes" << std::endl;
                    }
                    if ( fleeWalk ) {
                        fleeWalk = false;
                        afterBlows( now );
                    }
                    else if ( sparksAngle >= 0 )
                        startSparks( sparksAngle, now ); // S4d: Sparks once the caster arrives
                    else if ( attackTarget >= 0 )
                        startExchange( attackTarget, now );
                    else if ( gateAttack )
                        startGateBlow( gateAttackAngle, now ); // C16b: arrived before the gate
                    else
                        endTurn( now );
                }
                changed = true;
            }
            else if ( gateHolds )
                changed = true;
            // S6: the caster's cast_spell animation - the spell goes off at its key frame, the turn ends (when it was to) with it.
            if ( advanceCast( now ) )
                changed = true;
            // S6, FUN_007DE960: the walker's walk sound loops while it walks.
            AudioManager::setMoveSound( walk.active() && !CombatSounds::muted() ? CombatSounds::walkResource( scene.armies.figures[static_cast<size_t>( walk.figure() )] )
                                                                                : std::string() );
            // C16b: the blow on the gate lands at the swing's key frame.
            if ( gateBlowDamage >= 0 && exchange.active() && now >= exchange.swingKey() )
                landGateBlow( now );
            if ( exchange.active() ) {
                scene.missiles = exchange.missiles( scene.field, now );
                const bool going = exchange.update( scene.armies, now );
                spawnNumbers( exchange, now );
                numbersShown = exchange.losses().size();
                if ( !going )
                    finishExchange( now );
                changed = true;
            }
            // C12a: the pause after the last stack fell is over - the results dialog.
            if ( endAt != 0 && now >= endAt ) {
                std::cout << "Combat results shown" << std::endl;
                draw( now );
                display.render();
                Cursor::Get().SetThemes( Cursor::POINTER, true );
                showCombatResults( scene.armies, endWinner );
                return finish( endWinner < 0 ? CombatOutcome::BOTH_DIED : endWinner == 0 ? CombatOutcome::WON : CombatOutcome::LOST );
            }
            // C10c: a lost turn's pause over - the next stack.
            if ( lostTurnUntil != 0 && now >= lostTurnUntil ) {
                lostTurnUntil = 0;
                startTurn( now );
                changed = true;
            }
            // C9: a bad-morale freeze over - the next stack's turn; the morale messages on the panel.
            if ( moralePauseUntil != 0 && now >= moralePauseUntil ) {
                moralePauseUntil = 0;
                if ( frozenFigure >= 0 ) {
                    scene.armies.figures[static_cast<size_t>( frozenFigure )].action = "wait";
                    scene.armies.figures[static_cast<size_t>( frozenFigure )].frame = -1;
                    frozenFigure = -1;
                }
                startTurn( now );
                changed = true;
            }
            for ( const auto & [figure, key] : moraleEvents ) {
                postMessage( figure, key, now );
                changed = true;
            }
            moraleEvents.clear();
            if ( acting >= 0 && computerUntil != 0 && now >= computerUntil ) {
                computerUntil = 0;
                if ( const int32_t leave = suggestGiveUp() ) {
                    const ResultInfo ended{ leave, scene.armies.sides[0].retreatTown };
                    showCombatResults( scene.armies, 1, &ended );
                    return finish( leave == 1 ? CombatOutcome::RETREATED : CombatOutcome::SURRENDERED );
                }
                if ( const int32_t gone = enemyGivesUp() ) {
                    const ResultInfo ended{ gone, scene.armies.sides[1].retreatTown, gone == 6 ? surrenderCost( scene.armies, 1 ) : 0 };
                    showCombatResults( scene.armies, 0, &ended );
                    return finish( gone == 5 ? CombatOutcome::ENEMY_RETREATED : CombatOutcome::ENEMY_SURRENDERED );
                }
                autoTurn( now ); // C13a: the computer acts
                changed = true;
            }

            const engine4heroes::Point mouse = events.getMouseCursorPos();
            const bool held = events.isMouseLeftButtonPressed();
            // COMBAT.md 10h: the stack under the mouse fidgets, the action's targets get their shadow; one-shot actions run out.
            if ( updateHover( mouse, now ) )
                changed = true;
            if ( updateIdleFidget( now ) )
                changed = true;
            advanceOneShots( now );
            bool redraw = changed;
            if ( std::vector<int32_t> frames = scene.frames( now ); changed || frames != shownFrames ) {
                shownFrames = std::move( frames );
                ground = scene.render( now );
                redraw = true;
            }
            if ( std::string state = panelState( now ); state != shownPanel ) {
                shownPanel = std::move( state );
                redraw = true;
            }
            const bool rightHeld = events.isMouseRightButtonPressed();
            if ( mouse.x != lastMouse.x || mouse.y != lastMouse.y || held != wasHeld || ( rightHeld && !rightWasHeld ) ) {
                lastMouse = mouse;
                wasHeld = held;
                restingSince = now;
                if ( !balloonText.empty() ) {
                    balloonText.clear();
                    redraw = true;
                }
                redraw = true;
            }
            // Help (UI.md): a right press on a panel element shows its right-click text while held; the mouse resting on
            // one for a second shows its balloon.
            // C8c, FUN_0056C9D0: a right press on a stack shows its movement shadow (with the option on) and its dialog while
            // the button is held (COMBAT.md 16).
            if ( rightHeld && !rightWasHeld && !walk.active() && !exchange.active() ) {
                if ( const int32_t shown = stackAt( mouse ); shown >= 0 ) {
                    const CombatTurns::Reach saved = scene.reach;
                    if ( combatOptions.movementShadow )
                        scene.reach = CombatTurns::search( scene.armies, static_cast<size_t>( shown ), scene.obstacleList );
                    ground = scene.render( now );
                    // COMBAT.md 16d: the dialog is a t_popup_window kept at battlefield +0x360 until its OK button closes it (FUN_0071F5F0(1) ->
                    // vtable +0x3C FUN_006A6750 -> FUN_0056CBB0), not when the button is let go; the curse and blessing scroll bars page the spells.
                    // 🟡 Escape / Enter close it too (not traced); the computer's turn closing it (FUN_00567D00) does not arise - it is the player's.
                    const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( shown )];
                    const std::array<std::vector<int32_t>, 2> lists = stackSpellLists( figure );
                    std::array<int32_t, 2> pages{ 0, 0 };
                    std::array<Game::ScrollInput, 2> scrolls;
                    std::vector<std::pair<std::string, engine4heroes::Rect>> pieces;
                    const auto pieceArea = [&pieces]( const std::string & name ) {
                        for ( const auto & [pieceName, rect] : pieces )
                            if ( pieceName == name )
                                return rect;
                        return engine4heroes::Rect{ 0, 0, 0, 0 };
                    };
                    showCombatPointer();
                    int32_t okLook = -1;
                    bool dialogChanged = true;
                    while ( events.HandleEvents( true, true ) ) {
                        for ( size_t which = 0; which < 2; ++which ) {
                            if ( lists[which].size() <= 4 )
                                continue;
                            const engine4heroes::Rect bar = pieceArea( which == 0 ? "curse_scrollbar" : "blessing_scrollbar" );
                            scrolls[which].setGeometry( { bar.x, bar.y, bar.width, 50 }, { bar.x, bar.y + bar.height - 56, bar.width, 56 },
                                                        { bar.x, bar.y + 50, bar.width, std::max( 0, bar.height - 106 ) }, 27, true );
                            scrolls[which].setRange( 0, lastSpellPage( lists[which] ) );
                            scrolls[which].setValue( pages[which] );
                            if ( scrolls[which].handle( events, &dialogChanged ) )
                                dialogChanged = true;
                            pages[which] = scrolls[which].value();
                        }
                        const engine4heroes::Rect ok = pieceArea( "ok_button" );
                        if ( events.MouseClickLeft( ok ) || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) )
                            break;
                        const int32_t look = events.isMouseLeftButtonPressedAndHeldInArea( ok ) ? 2 : events.isMouseCursorPosInArea( ok ) ? 1 : 0;
                        if ( look != okLook || dialogChanged ) {
                            okLook = look;
                            dialogChanged = false;
                            draw( now );
                            drawCreatureDialog( display, figure, pieces, pages, okLook, { scrolls[0].pressedArrow( events ), scrolls[1].pressedArrow( events ) } );
                            display.render();
                        }
                    }
                    shownCursor.clear();
                    scene.reach = saved;
                    ground = scene.render( clock() );
                    rightWasHeld = events.isMouseRightButtonPressed();
                    redraw = true;
                }
            }
            if ( rightHeld && !rightWasHeld ) {
                engine4heroes::Rect area{ 0, 0, 0, 0 };
                if ( const std::string item = panelHelpAt( mouse, area ); !item.empty() ) {
                    draw( now );
                    Game::showRightClickHelp( Game::interfaceHelpTexts( "combat_screen", item ).second, area.x + area.width / 2, area.y + area.height );
                    redraw = true;
                }
            }
            rightWasHeld = rightHeld;
            if ( balloonText.empty() && !held && !rightHeld && now - restingSince >= 1000 && restingSince != restingShown ) {
                restingShown = restingSince;
                engine4heroes::Rect area{ 0, 0, 0, 0 };
                if ( const std::string item = panelHelpAt( mouse, area ); !item.empty() ) {
                    balloonText = Game::interfaceHelpTexts( "combat_screen", item ).first;
                    balloonAt = mouse;
                    redraw = redraw || !balloonText.empty();
                }
                else if ( castingSpell >= 0 && aimsAtPoint( castingSpell ) ) {
                    // S4b (FUN_005B7370): aiming an area spell, "cast_spell.spells" where the blast takes an enemy, else "no_enemies.spells".
                    if ( const SpellAim aim = spellAim( castingSpell, mouse ); aim.valid ) {
                        std::string text = Game::Town::stringsText( aim.unseen ? "cannot_see_cell.spells" : aim.enemy ? "cast_spell.spells" : "no_enemies.spells" );
                        for ( const char * token : { "%Spell_name", "%spell_name" } )
                            text = replaceAll( text, token, Game::Spells::info( castingSpell ).name );
                        balloonText = text;
                        balloonAt = mouse;
                        redraw = redraw || !balloonText.empty();
                    }
                }
                else if ( castingSpell == 14 && ( layout.battlefield & mouse ) ) {
                    // S4d (FUN_008674A0): Sparks - why it cannot go (no_enemies / no_angle / too_far / the target check's), else the target check's text.
                    int32_t sparked = -1;
                    std::string refusal;
                    const CombatMelee::Place * place = sparksPlace( mouse, sparked, refusal );
                    std::string text = place != nullptr && sparked >= 0 ? spellTargetCheck( 14, static_cast<size_t>( sparked ) ).second
                                       : refusal.rfind( "=", 0 ) == 0 ? refusal.substr( 1 )
                                                                       : Game::Town::stringsText( refusal );
                    for ( const char * token : { "%Spell_name", "%spell_name" } )
                        text = replaceAll( text, token, Game::Spells::info( 14 ).name );
                    balloonText = text;
                    balloonAt = mouse;
                    redraw = redraw || !balloonText.empty();
                }
                else if ( hovered >= 0 ) {
                    // S2: while a spell waits for a target, the stack's help text is the target check's (FUN_005B7660): "Cast .. on .." or why not.
                    if ( castingSpell >= 0 ) {
                        balloonText = spellTargetCheck( castingSpell, static_cast<size_t>( hovered ) ).second;
                        balloonAt = mouse;
                        redraw = redraw || !balloonText.empty();
                    }
                    else {
                        // COMBAT.md 10h, FUN_00571A50: the battlefield's help text is the stack's name for its count (FUN_00656890: the
                        // Name for one, else the Plural Name); a hero's is its own name (C11c).
                        const CombatArmies::Figure & figure = scene.armies.figures[static_cast<size_t>( hovered )];
                        if ( figure.stack.hero ) {
                            balloonText = figure.stack.heroName;
                            balloonAt = mouse;
                            redraw = redraw || !balloonText.empty();
                        }
                        else if ( const Game::Town::CreatureInfo * info = Game::Town::creatureInfoById( figure.stack.creature ) ) {
                            balloonText = figure.stack.count == 1 ? info->name : info->plural;
                            balloonAt = mouse;
                            redraw = true;
                        }
                    }
                }
            }
            updateCursor( mouse, now );
            if ( redraw ) {
                draw( now );
                display.render();
            }
        }

        Cursor::Get().SetThemes( Cursor::POINTER, true );
        std::cout << "Left the battle (no result yet)" << std::endl;
        return finish( CombatOutcome::LEFT );
    }

    void playGameOverVideo( const bool won )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        std::unique_ptr<Video::Player> player = Video::Player::open( won ? "win_game" : "lose_game" );
        if ( player == nullptr )
            return;
        Video::Speaker speaker;
        engine4heroes::Image picture;
        const auto started = std::chrono::steady_clock::now();
        int32_t due = player->next( picture );
        speaker.queue( player->takeAudio(), player->audioRate() );
        engine4heroes::Fill( display, 0, 0, display.width(), display.height(), 0xFF000000u );
        display.render();
        while ( events.HandleEvents( true, true ) ) {
            if ( events.MouseClickLeft() || events.isMouseRightButtonPressed() || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE )
                 || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) || events.isKeyPressed( engine4heroes::Key::KEY_SPACE ) )
                break;
            if ( due < 0 )
                continue; // its last picture stays until a click or a key
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>( std::chrono::steady_clock::now() - started ).count();
            if ( elapsed < due )
                continue;
            engine4heroes::Blit( picture, display, ( display.width() - picture.width() ) / 2, ( display.height() - picture.height() ) / 2 );
            display.render();
            due = player->next( picture );
            speaker.queue( player->takeAudio(), player->audioRate() );
        }
        speaker.clear();
    }
}
