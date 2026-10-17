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

#include "game_mainmenu.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cassert>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#include "adv_object_model.h"
#include "audio.h"
#include "audio_manager.h"
#include "configuration.h"
#include "game_adventuremap.h"
#include "game_assets.h"
#include "game_highscores.h"
#include "game_mainmenu_ui.h"
#include "game_scrollbar.h"
#include "game_townscreen.h"
#include "game_spells.h"
#include "game_town.h"
#include "game_window_layer.h"
#include "h4d_file.h"
#include "image.h"
#include "image_tool.h"
#include "localevent.h"
#include "math_base.h"
#include "resource_id.h"
#include "screen.h"
#include "serialize.h"
#include "save_manager.h"
#include "ui_base.h"
#include "ui_button.h"
#include "ui_text.h"
#include "zzlib.h"

#include <SDL3/SDL_mouse.h>

namespace
{
    // Persisted across dialog opens (survives closing/reopening "Show:", but not process restart),
    // shared between showScenarioColumnFilterDialog (which edits it) and showScenarioDialog (which
    // reads it to decide which of the scenario list's columns to render). Human Players and Number
    // of Allies have no corresponding column yet - toggling them has no visible effect for now.
    struct ScenarioColumnVisibility
    {
        bool mapSize = true;
        bool difficulty = true;
        bool players = true;
        bool humanPlayers = false;
        bool allies = false;
        bool mapType = true;
    };
    ScenarioColumnVisibility scenarioColumnVisibility;

    class BackgroundButtonUpdater final : public engine4heroes::ActionObject
    {
    public:
        explicit BackgroundButtonUpdater( const engine4heroes::Image & background, const engine4heroes::Rect textArea, std::string text )
            : _background{ background }
            , _textArea{ textArea }
            , _text{ std::move( text ) }
        {
            // Do nothing.
        }

    protected:
        void preRenderUpdate( const ActionObject * object, const engine4heroes::Rect & renderArea ) override
        {
            assert( object != nullptr );

            auto & display = engine4heroes::Display::instance();
            engine4heroes::Copy( _background, renderArea.x, renderArea.y, display, renderArea.x, renderArea.y, renderArea.width, renderArea.height );
        }

        void postRenderUpdate( const ActionObject * object, const engine4heroes::Rect & /*renderArea*/ ) override
        {
            assert( object != nullptr );

            auto & display = engine4heroes::Display::instance();
            // Was FontType::largeWhite() - before the font-color engine fix, WHITE silently rendered as
            // black for this size (a pre-existing bug), which is how this label has always looked here.
            // Now that WHITE genuinely renders white, keep this specific label's prior appearance.
            const engine4heroes::Text text{ _text, { engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY } };
            text.draw( _textArea.x, _textArea.y, _textArea.width, display );
        }

    private:
        const engine4heroes::Image & _background;
        const engine4heroes::Rect _textArea;
        const std::string _text;
    };

    engine4heroes::Rect getImageRect( const engine4heroes::Sprite & image )
    {
        return { image.x(), image.y(), image.width(), image.height() };
    }

    void drawDialogTitle( const std::string & value, const engine4heroes::Rect & area, engine4heroes::Image & output )
    {
        // The original uses the 36px antique font stored in the game archive. Rendering those
        // glyphs directly keeps their fine strokes; scaling the 26px font made this heading bold.
        const engine4heroes::Text text{ value, { engine4heroes::FontSize::TITLE, engine4heroes::FontColor::GRAY } };
        text.draw( area.x, area.y + ( area.height - text.height() ) / 2, area.width, output );
    }

    void tintSavedGameSelection( engine4heroes::Image & output, const engine4heroes::Rect & area )
    {
        const engine4heroes::Rect clipped = area ^ engine4heroes::Rect{ 0, 0, output.width(), output.height() };
        if ( clipped.width <= 0 || clipped.height <= 0 )
            return;

        // Measured against the untouched load-dialog background from the original game: its
        // selection is a translucent violet-blue tint, not a flat fill. Keeping the parchment
        // underneath visible reproduces both the original hue and its texture variation.
        constexpr uint32_t tintAlpha = 168;
        constexpr uint32_t inverseAlpha = 255 - tintAlpha;
        constexpr uint32_t tintRed = 22;
        constexpr uint32_t tintGreen = 18;
        constexpr uint32_t tintBlue = 181;
        for ( int32_t y = clipped.y; y < clipped.y + clipped.height; ++y ) {
            uint32_t * pixel = output.image() + static_cast<size_t>( y ) * output.width() + clipped.x;
            for ( int32_t x = 0; x < clipped.width; ++x, ++pixel ) {
                const uint32_t red = ( ( *pixel & 0xFF ) * inverseAlpha + tintRed * tintAlpha + 127 ) / 255;
                const uint32_t green = ( ( ( *pixel >> 8 ) & 0xFF ) * inverseAlpha + tintGreen * tintAlpha + 127 ) / 255;
                const uint32_t blue = ( ( ( *pixel >> 16 ) & 0xFF ) * inverseAlpha + tintBlue * tintAlpha + 127 ) / 255;
                *pixel = ( *pixel & 0xFF000000u ) | red | ( green << 8 ) | ( blue << 16 );
            }
        }
    }

    int32_t getGameResourceId()
    {
        auto & display = engine4heroes::Display::instance();
        if ( display.width() == 800 && display.height() == 600 ) {
            return ImageId::LAYERS_MENU_MAIN_0800;
        }
        if ( display.width() == 1024 && display.height() == 768 ) {
            return ImageId::LAYERS_MENU_MAIN_1024;
        }
        if ( display.width() == 1280 && display.height() == 1024 ) {
            return ImageId::LAYERS_MENU_MAIN_1280;
        }

        // Do something about it!
        assert( 0 );
        return {};
    }

    void updateReleaseIndex( const LocalEvent & eventHandler, engine4heroes::Button & button, const engine4heroes::Image & background, engine4heroes::Image & output )
    {
        const uint32_t index = eventHandler.isMouseCursorPosInArea( button.area() ) ? ( button.pressedIndex() - 1 ) : ( button.pressedIndex() + 1 );
        if ( eventHandler.isMouseLeftButtonPressedAndHeldInArea( button.area() ) ) {
            return;
        }

        const engine4heroes::Rect areaBefore{ button.area() };
        if ( button.setReleaseIndex( index ) ) {
            const engine4heroes::Rect areaAfter{ button.area() };
            if ( areaBefore != areaAfter ) {
                engine4heroes::Copy( background, areaBefore.x, areaBefore.y, output, areaBefore.x, areaBefore.y, areaBefore.width, areaBefore.height );
                button.draw( output );
            }
        }
    }

    void drawDialogPart( const engine4heroes::Sprite & part, const int32_t x, const int32_t y, engine4heroes::Image & output )
    {
        engine4heroes::Blit( part, output, x + part.x(), y + part.y() );
    }

    void drawDialogPaper( const int32_t x, const int32_t y, const int32_t width, const int32_t height, engine4heroes::Image & output )
    {
        // Frame 0 contains the opaque parchment used by the generic dialog (a 161x161 texture).
        // Copy a large clean patch so the tile repeats far less often across bigger dialogs -
        // the previous 64px patch made the same blotch pattern visibly repeat every ~62px.
        const auto & paper = Assets::getImage( ImageId::LAYERS_DIALOG_GENERIC, 0 );
        constexpr int32_t sourceX = 15;
        constexpr int32_t sourceY = 15;
        constexpr int32_t tileSize = 130;
        constexpr int32_t tileStep = tileSize - 2;
        for ( int32_t offsetY = 0; offsetY < height; offsetY += tileStep ) {
            for ( int32_t offsetX = 0; offsetX < width; offsetX += tileStep ) {
                const int32_t copyWidth = std::min( tileSize, width - offsetX );
                const int32_t copyHeight = std::min( tileSize, height - offsetY );
                engine4heroes::Blit( paper, sourceX, sourceY, output, x + offsetX, y + offsetY, copyWidth, copyHeight );
            }
        }
    }

    void tileDialogPart( const engine4heroes::Sprite & part, const engine4heroes::Rect & area, engine4heroes::Image & output )
    {
        for ( int32_t y = 0; y < area.height; y += part.height() ) {
            for ( int32_t x = 0; x < area.width; x += part.width() ) {
                engine4heroes::Blit( part, 0, 0, output, area.x + x, area.y + y, std::min( part.width(), area.width - x ),
                                     std::min( part.height(), area.height - y ) );
            }
        }
    }

    void drawGenericDialog( const int32_t x, const int32_t y, const int32_t width, const int32_t height, engine4heroes::Image & output )
    {
        const auto & topLeft = Assets::getImage( ImageId::LAYERS_DIALOG_GENERIC, 9 );
        const auto & topRight = Assets::getImage( ImageId::LAYERS_DIALOG_GENERIC, 10 );
        const auto & bottomLeft = Assets::getImage( ImageId::LAYERS_DIALOG_GENERIC, 3 );
        const auto & bottomRight = Assets::getImage( ImageId::LAYERS_DIALOG_GENERIC, 4 );
        const auto & top = Assets::getImage( ImageId::LAYERS_DIALOG_GENERIC, 8 );
        const auto & bottom = Assets::getImage( ImageId::LAYERS_DIALOG_GENERIC, 2 );
        const auto & left = Assets::getImage( ImageId::LAYERS_DIALOG_GENERIC, 6 );
        const auto & right = Assets::getImage( ImageId::LAYERS_DIALOG_GENERIC, 7 );

        drawDialogPaper( x + 4, y + 4, width - 8, height - 8, output );
        tileDialogPart( top, { x + topLeft.width(), y, width - topLeft.width() - topRight.width(), top.height() }, output );
        tileDialogPart( bottom, { x + bottomLeft.width(), y + height - bottom.height(), width - bottomLeft.width() - bottomRight.width(), bottom.height() }, output );
        tileDialogPart( left, { x, y + topLeft.height(), left.width(), height - topLeft.height() - bottomLeft.height() }, output );
        tileDialogPart( right, { x + width - right.width(), y + topRight.height(), right.width(), height - topRight.height() - bottomRight.height() }, output );
        engine4heroes::Blit( topLeft, output, x, y );
        engine4heroes::Blit( topRight, output, x + width - topRight.width(), y );
        engine4heroes::Blit( bottomLeft, output, x, y + height - bottomLeft.height() );
        engine4heroes::Blit( bottomRight, output, x + width - bottomRight.width(), y + height - bottomRight.height() );
    }

    void drawDialogTextPanel( const int32_t x, const int32_t y, const int32_t width, const int32_t height, engine4heroes::Image & output )
    {
        const auto part = []( const uint32_t index ) -> const engine4heroes::Sprite & {
            return Assets::getImage( ImageId::LAYERS_DIALOG_TITLE, index );
        };

        drawDialogPaper( x + 4, y + 4, width - 8, height - 8, output );
        tileDialogPart( part( 8 ), { x + part( 9 ).width(), y, width - part( 9 ).width() - part( 10 ).width(), part( 8 ).height() }, output );
        tileDialogPart( part( 2 ),
                        { x + part( 3 ).width(), y + height - part( 2 ).height(), width - part( 3 ).width() - part( 4 ).width(), part( 2 ).height() },
                        output );
        tileDialogPart( part( 6 ), { x, y + part( 9 ).height(), part( 6 ).width(), height - part( 9 ).height() - part( 3 ).height() }, output );
        tileDialogPart( part( 7 ),
                        { x + width - part( 7 ).width(), y + part( 10 ).height(), part( 7 ).width(), height - part( 10 ).height() - part( 4 ).height() },
                        output );
        engine4heroes::Blit( part( 9 ), output, x, y );
        engine4heroes::Blit( part( 10 ), output, x + width - part( 10 ).width(), y );
        engine4heroes::Blit( part( 3 ), output, x, y + height - part( 3 ).height() );
        engine4heroes::Blit( part( 4 ), output, x + width - part( 4 ).width(), y + height - part( 4 ).height() );
    }

    // Returns true when the checkmark is selected. A confirmation dialog also
    // shows the cancel button; an information dialog has only the checkmark.
    bool showMessageDialog( const std::string & message, const bool showCancel, const bool preview = false,
                            const bool useOriginalConfirmationLayout = false, const std::function<void()> & updateBackground = {} )
    {
        auto & display = engine4heroes::Display::instance();
        auto & eventHandler = LocalEvent::Get();

        engine4heroes::Image menuSnapshot;
        engine4heroes::Copy( display, menuSnapshot );

        const int32_t dialogWidth = useOriginalConfirmationLayout ? 280 : ( message.size() > 40 ? 320 : 228 );
        const engine4heroes::Text prompt{ message, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
        const int32_t textPanelWidth = dialogWidth - 20;
        const int32_t textPanelHeight = std::max( 32, prompt.height( textPanelWidth - 24 ) + 10 );
        const int32_t buttonY = 10 + textPanelHeight + 13;
        const int32_t dialogHeight = buttonY + 44 + ( useOriginalConfirmationLayout ? 14 : 20 );
        int32_t dialogX = ( display.width() - dialogWidth ) / 2;
        int32_t dialogY = ( display.height() - dialogHeight ) / 2;

        // Original button frames: disabled=0, glowing hover=1, pressed=2, idle=3.
        engine4heroes::Button cancelButton{ ImageId::LAYERS_BUTTON_CANCEL, 3, 2 };
        engine4heroes::Button okayButton{ ImageId::LAYERS_BUTTON_OK, 3, 2 };
        bool dragging = false;
        bool mouseWasDown = false;
        engine4heroes::Point dragOffset;
        auto nextBackgroundFrame = std::chrono::steady_clock::now();
        const auto refreshBackground = [&]() {
            if ( !updateBackground || std::chrono::steady_clock::now() < nextBackgroundFrame )
                return false;
            engine4heroes::Copy( menuSnapshot, display );
            updateBackground();
            engine4heroes::Copy( display, menuSnapshot );
            nextBackgroundFrame = std::chrono::steady_clock::now() + std::chrono::milliseconds( 16 );
            return true;
        };

        const auto redraw = [&]() {
            engine4heroes::Copy( menuSnapshot, display );

            drawGenericDialog( dialogX, dialogY, dialogWidth, dialogHeight, display );
            drawDialogTextPanel( dialogX + 10, dialogY + 10, textPanelWidth, textPanelHeight, display );
            // The existing font selector maps SMALL/GRAY to original Antique 16.
            prompt.draw( dialogX + 22, dialogY + 15, textPanelWidth - 24, display );

            if ( useOriginalConfirmationLayout && showCancel ) {
                constexpr int32_t buttonGap = 12;
                const int32_t firstButtonX = dialogX + ( dialogWidth - 2 * 76 - buttonGap ) / 2;
                cancelButton.setPosition( firstButtonX, dialogY + buttonY );
                okayButton.setPosition( firstButtonX + 76 + buttonGap, dialogY + buttonY );
            }
            else {
                cancelButton.setPosition( dialogX + 32, dialogY + buttonY );
                okayButton.setPosition( showCancel ? dialogX + dialogWidth - 32 - 76 : dialogX + ( dialogWidth - 76 ) / 2, dialogY + buttonY );
            }
            if ( showCancel )
                cancelButton.draw( display );
            okayButton.draw( display );
            display.render();
        };

        redraw();
        if ( preview ) {
            engine4heroes::save( display, "quit-popup-preview.png" );
            return false;
        }
        while ( eventHandler.HandleEvents( true, true ) ) {
            const bool backgroundChanged = refreshBackground();
            const bool mouseDown = eventHandler.isMouseLeftButtonPressed();
            if ( mouseDown && !mouseWasDown
                 && ( ( showCancel && eventHandler.isMouseLeftButtonPressedInArea( cancelButton.area() ) )
                      || eventHandler.isMouseLeftButtonPressedInArea( okayButton.area() ) ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
            }
            mouseWasDown = mouseDown;
            const engine4heroes::Rect dragArea{ dialogX + 8, dialogY + 8, dialogWidth - 16, textPanelHeight + 4 };
            if ( !dragging && eventHandler.isMouseLeftButtonPressedInArea( dragArea ) ) {
                dragging = true;
                dragOffset = eventHandler.getMouseCursorPos() - engine4heroes::Point{ dialogX, dialogY };
            }
            if ( dragging && eventHandler.hasMouseMoved() ) {
                const auto mouse = eventHandler.getMouseCursorPos();
                dialogX = std::clamp( mouse.x - dragOffset.x, 0, display.width() - dialogWidth );
                dialogY = std::clamp( mouse.y - dragOffset.y, 0, display.height() - dialogHeight );
                redraw();
            }
            if ( eventHandler.isMouseLeftButtonReleased() )
                dragging = false;

            bool hoverChanged = false;
            for ( auto * button : { &cancelButton, &okayButton } ) {
                if ( !showCancel && button == &cancelButton )
                    continue;
                hoverChanged |= button->setReleaseIndex( !dragging && eventHandler.isMouseCursorPosInArea( button->area() ) ? 1 : 3 );
            }
            if ( hoverChanged || backgroundChanged )
                redraw();

            if ( showCancel )
                cancelButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( cancelButton.area() ) );
            okayButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( okayButton.area() ) );

            if ( ( showCancel && eventHandler.MouseClickLeft( cancelButton.area() ) ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                engine4heroes::Copy( menuSnapshot, display );
                display.render();
                return false;
            }
            if ( eventHandler.MouseClickLeft( okayButton.area() ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) {
                // Information popups return to their caller, so restore the
                // screen they covered. Confirmation popups leave it visible
                // only when the caller is about to quit the application.
                if ( !showCancel ) {
                    engine4heroes::Copy( menuSnapshot, display );
                    display.render();
                }
                return true;
            }
        }
        return true;
    }

    // Letters and digits only, lower case: "Warlord's Ring", "Warlords Ring" and "warlords_ring" all
    // become "warlordsring".
    std::string looseKey( const std::string & value )
    {
        std::string result;
        for ( const unsigned char c : value ) {
            if ( std::isalnum( c ) )
                result += static_cast<char>( std::tolower( c ) );
        }
        return result;
    }

    // An artifact's row of table.artifacts.h4d (Keyword, File, Name, Name With Article, ...), found
    // by the keyword its adventure-map model carries as minor type ("artifacts.amulets.Anhk of Life"
    // -> "ankh_of_life"). Null if either is missing.
    struct ArtifactText
    {
        std::string keyword;
        std::string name;
        std::string nameWithArticle;
        std::string pickUpText; // "Pick Up Text", shown when a hero picks it up from the map
        std::string helpText; // "Help Text": what it does (K3b: an artifact's right-click on the map, FUN_004306E0)
        int32_t cost{ 0 }; // "Cost", in gold: what a Blacksmith asks for it (FUN_00548710)
        std::string slot; // "Slot": Head .. Ring, Both Hands, Potion, Backpack (I1, Game::Inventory::slotType)
    };

    const ArtifactText * findArtifactText( const std::string & artifact )
    {
        static const std::unordered_map<std::string, ArtifactText> rows = []() {
            std::unordered_map<std::string, ArtifactText> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.artifacts.h4d" );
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
                // Keyword, File, Name, Name With Article, Slot, Cost, Level, Help Text, Pick Up Text, ...
                if ( cells.size() >= 4 && !cells[0].empty() )
                    result[looseKey( cells[0] )]
                        = { cells[0], cells[2], cells[3], cells.size() >= 9 ? cells[8] : std::string(), cells.size() >= 8 ? cells[7] : std::string(),
                            cells.size() >= 6 ? std::atoi( cells[5].c_str() ) : 0, cells.size() >= 5 ? cells[4] : std::string() };
            }
            return result;
        }();
        // A parchment or scroll carries its spell after a '|' (spellArtifact).
        const AdvObject::Model * model = AdvObject::model( AdvObject::resourceName( artifact.substr( 0, artifact.find( '|' ) ) ) );
        if ( model == nullptr )
            return nullptr;
        const auto row = rows.find( looseKey( model->minorType ) );
        return row == rows.end() ? nullptr : &row->second;
    }

    // An artifact's icon from the layers.icons.artifacts.* sets, whose images are named after the
    // artifact (its keyword, name or model name, spelt loosely).
    engine4heroes::Sprite findArtifactIcon( const std::string & spellArtifact )
    {
        const std::string artifact = spellArtifact.substr( 0, spellArtifact.find( '|' ) ); // a parchment's spell does not change its icon
        std::vector<std::string> wanted{ looseKey( artifact.substr( artifact.rfind( '.' ) + 1 ) ) };
        if ( const ArtifactText * text = findArtifactText( artifact ) ) {
            wanted.push_back( looseKey( text->keyword ) );
            wanted.push_back( looseKey( text->name ) );
        }
        for ( const char * resource : { "layers.icons.artifacts.item.h4d", "layers.icons.artifacts.armor.h4d", "layers.icons.artifacts.weapon.h4d",
                                        "layers.icons.artifacts.special.h4d" } ) {
            const std::vector<uint8_t> data = Assets::getRawResource( resource );
            if ( data.empty() )
                continue;
            std::vector<std::string> names;
            const std::vector<engine4heroes::Sprite> icons = File::getImages( resource, data, &names );
            for ( size_t i = 0; i < icons.size() && i < names.size(); ++i ) {
                if ( std::find( wanted.begin(), wanted.end(), looseKey( names[i] ) ) != wanted.end() )
                    return icons[i];
            }
        }
        return {};
    }

    // A hero statistic's icon from layers.icons.stats.44, whose images are named after the statistic
    // ("experience", "melee_defense", "melee_attack", "speed", "spell_points", ...) - the keywords
    // heroes4.exe's FUN_0055B850 is given (FUN_0055A640, FUN_0055BDE0, FUN_0055BBD0, FUN_0055B220).
    engine4heroes::Sprite findStatIcon( const std::string & statistic )
    {
        static const std::pair<std::vector<std::string>, std::vector<engine4heroes::Sprite>> set = []() {
            std::pair<std::vector<std::string>, std::vector<engine4heroes::Sprite>> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "layers.icons.stats.44.h4d" );
            if ( !data.empty() )
                result.second = File::getImages( "layers.icons.stats.44.h4d", data, &result.first );
            return result;
        }();
        for ( size_t i = 0; i < set.first.size() && i < set.second.size(); ++i )
            if ( looseKey( set.first[i] ) == looseKey( statistic ) )
                return set.second[i];
        return {};
    }

    // An image of any layers resource by its name, matched loosely ("6 LUck" is spelled that way in
    // layers.icons.morale.44).
    engine4heroes::Sprite findNamedIcon( const std::string & resource, const std::string & name )
    {
        static std::map<std::string, std::pair<std::vector<std::string>, std::vector<engine4heroes::Sprite>>> sets;
        auto found = sets.find( resource );
        if ( found == sets.end() ) {
            std::pair<std::vector<std::string>, std::vector<engine4heroes::Sprite>> result;
            const std::vector<uint8_t> data = Assets::getRawResource( resource );
            if ( !data.empty() )
                result.second = File::getImages( resource, data, &result.first );
            found = sets.emplace( resource, std::move( result ) ).first;
        }
        // Exactly (but for case) first: the loose key drops the sign, so "-1 Luck" and "1 Luck" meet.
        const auto lower = []( std::string text ) {
            std::transform( text.begin(), text.end(), text.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
            return text;
        };
        const auto & [names, images] = found->second;
        for ( size_t i = 0; i < names.size() && i < images.size(); ++i )
            if ( lower( names[i] ) == lower( name ) )
                return images[i];
        for ( size_t i = 0; i < names.size() && i < images.size(); ++i )
            if ( looseKey( names[i] ) == looseKey( name ) && ( names[i].find( '-' ) != std::string::npos ) == ( name.find( '-' ) != std::string::npos ) )
                return images[i];
        return {};
    }

    // A "layers" frame resource (dialog.generic, text_background.*) drawn as a 9-slice around an
    // area of any size, the way the original's t_bitmap_layer frame window does (FUN_008CD470 /
    // FUN_008CD890). Every such resource names its images in the same order: 0 Background,
    // 1 background_rect, 2 bottom, 3 bottom_left, 4 bottom_right, 5 client_area, 6 left, 7 right,
    // 8 top, 9 top_left, 10 top_right. The frame's own extent is the union of the eight border
    // images; client_area's insets from it are the padding around what the frame holds.
    struct LayerFrame
    {
        int32_t resource{};
        engine4heroes::Rect bounds;
        int32_t padLeft{};
        int32_t padTop{};
        int32_t padRight{};
        int32_t padBottom{};
    };

    LayerFrame getLayerFrame( const int32_t resource )
    {
        const auto part = [resource]( const uint32_t index ) -> const engine4heroes::Sprite & { return Assets::getImage( resource, index ); };
        int32_t left = INT32_MAX;
        int32_t top = INT32_MAX;
        int32_t right = INT32_MIN;
        int32_t bottom = INT32_MIN;
        for ( const uint32_t index : { 2u, 3u, 4u, 6u, 7u, 8u, 9u, 10u } ) {
            const auto & image = part( index );
            left = std::min( left, image.x() );
            top = std::min( top, image.y() );
            right = std::max( right, image.x() + image.width() );
            bottom = std::max( bottom, image.y() + image.height() );
        }
        const auto & client = part( 5 );
        return { resource,
                 { left, top, right - left, bottom - top },
                 client.x() - left,
                 client.y() - top,
                 right - ( client.x() + client.width() ),
                 bottom - ( client.y() + client.height() ) };
    }

    void drawLayerFrame( const LayerFrame & frame, const engine4heroes::Rect & area, engine4heroes::Image & output )
    {
        const auto part = [&frame]( const uint32_t index ) -> const engine4heroes::Sprite & { return Assets::getImage( frame.resource, index ); };
        const engine4heroes::Rect & b = frame.bounds;
        // Offsets of an image from the frame's left/top edge, or of its far side from the right/bottom edge.
        const auto fromLeft = [&b]( const engine4heroes::Sprite & image ) { return image.x() - b.x; };
        const auto fromTop = [&b]( const engine4heroes::Sprite & image ) { return image.y() - b.y; };
        const auto fromRight = [&b]( const engine4heroes::Sprite & image ) { return b.x + b.width - image.x(); };
        const auto fromBottom = [&b]( const engine4heroes::Sprite & image ) { return b.y + b.height - image.y(); };

        const auto & fill = part( 1 );
        tileDialogPart( part( 0 ),
                        { area.x + fromLeft( fill ), area.y + fromTop( fill ), area.width - fromLeft( fill ) - ( fromRight( fill ) - fill.width() ),
                          area.height - fromTop( fill ) - ( fromBottom( fill ) - fill.height() ) },
                        output );

        const auto & topLeft = part( 9 );
        const auto & topRight = part( 10 );
        const auto & bottomLeft = part( 3 );
        const auto & bottomRight = part( 4 );
        const int32_t innerLeft = area.x + fromLeft( topLeft ) + topLeft.width();
        const int32_t innerRight = area.x + area.width - fromRight( topRight );
        tileDialogPart( part( 8 ), { innerLeft, area.y + fromTop( part( 8 ) ), innerRight - innerLeft, part( 8 ).height() }, output );
        const int32_t innerBottomLeft = area.x + fromLeft( bottomLeft ) + bottomLeft.width();
        const int32_t innerBottomRight = area.x + area.width - fromRight( bottomRight );
        tileDialogPart( part( 2 ),
                        { innerBottomLeft, area.y + area.height - fromBottom( part( 2 ) ), innerBottomRight - innerBottomLeft, part( 2 ).height() }, output );
        const int32_t innerTop = area.y + fromTop( topLeft ) + topLeft.height();
        const int32_t innerBottom = area.y + area.height - fromBottom( bottomLeft );
        tileDialogPart( part( 6 ), { area.x + fromLeft( part( 6 ) ), innerTop, part( 6 ).width(), innerBottom - innerTop }, output );
        const int32_t innerTopRight = area.y + fromTop( topRight ) + topRight.height();
        const int32_t innerBottomOfRight = area.y + area.height - fromBottom( bottomRight );
        tileDialogPart( part( 7 ),
                        { area.x + area.width - fromRight( part( 7 ) ), innerTopRight, part( 7 ).width(), innerBottomOfRight - innerTopRight }, output );

        engine4heroes::Blit( topLeft, output, area.x + fromLeft( topLeft ), area.y + fromTop( topLeft ) );
        engine4heroes::Blit( topRight, output, area.x + area.width - fromRight( topRight ), area.y + fromTop( topRight ) );
        engine4heroes::Blit( bottomLeft, output, area.x + fromLeft( bottomLeft ), area.y + area.height - fromBottom( bottomLeft ) );
        engine4heroes::Blit( bottomRight, output, area.x + area.width - fromRight( bottomRight ), area.y + area.height - fromBottom( bottomRight ) );
    }

    // heroes4.exe's text layout for dialogs (FUN_0071C100 wraps greedily at a width). A line break
    // starts a new line (the town's growth popup puts one source of growth on each).
    std::vector<std::string> wrapWords( const std::string & text, const engine4heroes::FontType font, const int32_t width )
    {
        std::vector<std::string> lines;
        std::istringstream paragraphs( text );
        std::string paragraph;
        while ( std::getline( paragraphs, paragraph ) ) {
            std::istringstream words( paragraph );
            std::string word;
            std::string line;
            while ( words >> word ) {
                const std::string candidate = line.empty() ? word : line + " " + word;
                if ( !line.empty() && engine4heroes::Text{ candidate, font }.width() > width ) {
                    lines.push_back( line );
                    line = word;
                }
                else
                    line = candidate;
            }
            lines.push_back( line );
        }
        while ( !lines.empty() && lines.back().empty() )
            lines.pop_back();
        return lines;
    }

    // FUN_0071C5E0: the width a block of text is laid out at. It starts at its longest word (kept
    // within minWidth..maxWidth) and grows by half again until the text fits on one line, is at
    // least four times as wide as it is tall, or reaches maxWidth.
    int32_t fitTextWidth( const std::string & text, const engine4heroes::FontType font, const int32_t lineHeight, const int32_t minWidth,
                          const int32_t maxWidth )
    {
        int32_t longest = 0;
        std::istringstream words( text );
        std::string word;
        while ( words >> word )
            longest = std::max( longest, engine4heroes::Text{ word, font }.width() );
        int32_t width = std::max( minWidth, std::min( longest, std::max( 0, maxWidth ) ) );
        while ( true ) {
            const int32_t rows = static_cast<int32_t>( wrapWords( text, font, width ).size() );
            if ( rows <= 1 || width >= maxWidth || lineHeight * rows * 4 <= width )
                return width;
            width = std::min( width * 3 / 2, maxWidth );
        }
    }

    // An adventure-map message: heroes4.exe's t_basic_dialog (constructor FUN_00558050), which the
    // campfire (FUN_005AEDA0), the treasure objects (FUN_00474A70, FUN_00443E20, FUN_00468D90,
    // FUN_00446B30) and about 70 other visits use. From the top:
    // the "dialog.title" banner with the object's name, the message on a text_background scroll,
    // a row of item icons, their captions, and Okay - all inside a "dialog.generic" frame.
    // Layout (FUN_00558B90, FUN_00559210, FUN_005590A0, FUN_00559760, FUN_005584B0):
    // - message: 18 pt, width from fitTextWidth( 0 .. screen width - 150 ); on
    //   text_background.small below 60 px of text, text_background.large from 60 px;
    // - items: each a cell as wide as the widest icon or caption, 10 px apart, centred; icons
    //   bottom-aligned in their row, captions (fitTextWidth 40..160) below; 10 px between the
    //   scroll, the icon row, the caption row and the button;
    // - the frame's 15/15/14/16 padding is added around everything laid out from (15, 15), the
    //   banner at (0, 0) included, and everything but the banner is then centred in the padding.
    // ❓ Not yet: where the original puts the dialog (it anchors its bottom centre at a point the
    // visit passes in - centred here), a message taller than the screen - 200 px (the original
    // scrolls it), and splitting items over several rows when they are wider than the screen.
    // `question`: Okay and Cancel side by side (t_basic_dialog's yes/no, FUN_00559DA0) instead of Okay
    // alone; returns whether Okay was chosen.
    bool showMaterialsDialog( const std::string & titleText, const std::string & message, const std::vector<std::pair<int32_t, int32_t>> & materials,
                              const std::vector<std::string> & artifacts, const bool preview, const std::function<void()> & updateBackground,
                              const bool question = false, const std::vector<Game::AdventureStat> & stats = {},
                              const std::vector<Game::MessagePicture> & pictures = {} )
    {
        // H4_TEST_NO_DIALOGS=1 (tests only): the message is printed instead, a question answered Okay.
        if ( std::getenv( "H4_TEST_NO_DIALOGS" ) != nullptr && !preview ) {
            std::cout << "  Dialog" << ( question ? " (Okay)" : "" ) << ": " << ( titleText.empty() ? "" : titleText + ": " ) << message << std::endl;
            return true;
        }
        auto & display = engine4heroes::Display::instance();
        auto & eventHandler = LocalEvent::Get();
        // The message box moves (heroes4.exe t_basic_dialog; game_window_layer.h) - unless its caller keeps the
        // screen behind it alive itself.
        std::optional<Game::WindowLayer> windowLayer;
        if ( !updateBackground )
            windowLayer.emplace();

        engine4heroes::Image menuSnapshot;
        engine4heroes::Copy( display, menuSnapshot );

        // gold, wood, ore, crystal, sulfur, mercury, gems -> the frames of layers.materials (the
        // original's icon set; layers.icons.materials.32 holds the same images).
        constexpr std::array<uint32_t, 7> iconFrame{ 2, 6, 4, 0, 5, 3, 1 };
        constexpr std::array<const char *, 7> materialNames{ "gold", "wood", "ore", "crystal", "sulfur", "mercury", "gems" };
        constexpr int32_t lineHeight = 18;
        constexpr int32_t gap = 10;
        const engine4heroes::FontType font{ engine4heroes::FontSize::ADVENTURE_MESSAGE, engine4heroes::FontColor::GRAY };

        struct Item
        {
            engine4heroes::Sprite icon;
            // The icon's cell: artifacts sit on a 44 px square (FUN_0054E5F0), materials on their
            // own canvas.
            int32_t width{};
            int32_t height{};
            std::string caption;
            int32_t captionWidth{};
            std::vector<std::string> captionLines;
            // A picture built of several images instead of `icon` (MessagePicture).
            std::vector<std::pair<const engine4heroes::Sprite *, engine4heroes::Point>> layers;
        };
        std::vector<Item> items;
        for ( const auto & [material, amount] : materials ) {
            if ( material < 0 || material >= static_cast<int32_t>( iconFrame.size() ) )
                continue;
            const auto & icon = Assets::getImage( ImageId::LAYERS_ICONS_MATERIALS_32, iconFrame[static_cast<size_t>( material )] );
            // "%+i %s" (FUN_0055A040).
            items.push_back( { icon, icon.x() + icon.width(), icon.y() + icon.height(),
                               ( amount >= 0 ? "+" : "" ) + std::to_string( amount ) + " " + materialNames[static_cast<size_t>( material )] } );
        }
        // Captioned with the artifact's name (FUN_0055C300, FUN_00430430 mode 0).
        for ( const std::string & artifact : artifacts )
            items.push_back( { findArtifactIcon( artifact ), 44, 44, Game::artifactDisplayName( artifact ) } );
        // A hero statistic: its 44 px icon over "%+i <caption>" (FUN_0055B850).
        for ( const Game::AdventureStat & stat : stats )
            items.push_back( { stat.iconSet.empty() ? findStatIcon( stat.icon ) : findNamedIcon( stat.iconSet, stat.icon ), 44, 44,
                               !stat.label.empty() ? stat.label : ( stat.amount >= 0 ? "+" : "" ) + std::to_string( stat.amount ) + " " + stat.caption } );
        for ( const Game::MessagePicture & picture : pictures )
            items.push_back( { {}, picture.width, picture.height, picture.caption, 0, {}, picture.layers } );
        int32_t cellWidth = 0;
        int32_t iconRowHeight = 0;
        int32_t captionRowHeight = 0;
        for ( Item & item : items ) {
            item.captionWidth = fitTextWidth( item.caption, font, lineHeight, 40, 160 );
            item.captionLines = wrapWords( item.caption, font, item.captionWidth );
            cellWidth = std::max( { cellWidth, item.width, item.captionWidth } );
            iconRowHeight = std::max( iconRowHeight, item.height );
            captionRowHeight = std::max( captionRowHeight, static_cast<int32_t>( item.captionLines.size() ) * lineHeight );
        }
        const int32_t count = static_cast<int32_t>( items.size() );
        const int32_t rowWidth = count > 0 ? count * cellWidth + ( count - 1 ) * gap : 0;

        const int32_t textWidth = fitTextWidth( message, font, lineHeight, 0, display.width() - 150 );
        const std::vector<std::string> lines = wrapWords( message, font, textWidth );
        const int32_t textHeight = std::min( static_cast<int32_t>( lines.size() ) * lineHeight, display.height() - 200 );
        const LayerFrame scroll = getLayerFrame( textHeight < 60 ? ImageId::LAYERS_DIALOG_TITLE : ImageId::LAYERS_TEXT_BACKGROUND_LARGE );
        const int32_t scrollWidth = scroll.padLeft + textWidth + scroll.padRight;
        const int32_t scrollHeight = scroll.padTop + textHeight + scroll.padBottom;

        const LayerFrame frame = getLayerFrame( ImageId::LAYERS_DIALOG_GENERIC );
        const auto & banner = Assets::getImage( ImageId::LAYERS_DIALOG_TITLE_SCROLL, 0 );
        const auto & titleArea = Assets::getImage( ImageId::LAYERS_DIALOG_TITLE_SCROLL, 1 );
        // No title, no banner: FUN_00558B20 adds the title banner only for a title (the plain message
        // box FUN_00844CE0 has none - "The prison cells are empty." is the text scroll and Okay alone,
        // matched to a heroes4.exe screenshot, 2026-10-01).
        const bool hasBanner = !titleText.empty();
        constexpr int32_t buttonWidth = 76;
        constexpr int32_t buttonHeight = 44;

        const int32_t scrollY = hasBanner ? std::max( frame.padTop, banner.y() + banner.height() ) : frame.padTop;
        const int32_t iconsY = scrollY + scrollHeight + gap;
        const int32_t captionsY = count > 0 ? iconsY + iconRowHeight + gap : iconsY;
        const int32_t buttonY = count > 0 ? captionsY + captionRowHeight + gap : iconsY;
        const int32_t buttonsWidth = question ? 2 * buttonWidth + gap : buttonWidth;
        const int32_t contentWidth = std::max( { hasBanner ? banner.width() : 0, scrollWidth, frame.padLeft + rowWidth, frame.padLeft + buttonsWidth } );
        const int32_t dialogWidth = frame.padLeft + contentWidth + frame.padRight;
        const int32_t dialogHeight = frame.padTop + buttonY + buttonHeight + frame.padBottom;
        const int32_t dialogX = ( display.width() - dialogWidth ) / 2;
        const int32_t dialogY = ( display.height() - dialogHeight ) / 2;
        // Centred between the frame's padding.
        const auto centred = [&]( const int32_t width ) { return dialogX + frame.padLeft + ( dialogWidth - frame.padLeft - frame.padRight - width ) / 2; };

        engine4heroes::Button okayButton{ ImageId::LAYERS_BUTTON_OK, 3, 2 };
        okayButton.setPosition( centred( buttonsWidth ), dialogY + buttonY );
        engine4heroes::Button cancelButton{ ImageId::LAYERS_BUTTON_CANCEL, 3, 2 };
        cancelButton.setPosition( centred( buttonsWidth ) + buttonWidth + gap, dialogY + buttonY );
        bool mouseWasDown = false;
        auto nextBackgroundFrame = std::chrono::steady_clock::now();

        const auto drawLines = [&]( const std::vector<std::string> & text, const int32_t x, const int32_t y, const int32_t width ) {
            for ( size_t i = 0; i < text.size(); ++i )
                engine4heroes::Text{ text[i], font }.draw( x, y + static_cast<int32_t>( i ) * lineHeight, width, display );
        };

        const auto redraw = [&]() {
            engine4heroes::Copy( menuSnapshot, display );
            drawLayerFrame( frame, { dialogX, dialogY, dialogWidth, dialogHeight }, display );
            if ( hasBanner ) {
            const int32_t bannerX = dialogX + ( dialogWidth - banner.width() ) / 2;
            engine4heroes::Blit( banner, display, bannerX, dialogY + banner.y() );
            // The title: 20 pt (half the banner's text area) in that area.
            const engine4heroes::Text title{ titleText,
                                             { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } };
            title.draw( bannerX + titleArea.x(), dialogY + titleArea.y() + ( titleArea.height() - title.height() ) / 2, titleArea.width(), display );
            }

            const int32_t scrollX = centred( scrollWidth );
            drawLayerFrame( scroll, { scrollX, dialogY + scrollY, scrollWidth, scrollHeight }, display );
            drawLines( lines, centred( textWidth ), dialogY + scrollY + scroll.padTop, textWidth );

            int32_t cellX = centred( rowWidth );
            for ( const Item & item : items ) {
                if ( !item.icon.empty() ) {
                    const int32_t iconX = cellX + ( cellWidth - item.width ) / 2;
                    const int32_t iconY = dialogY + iconsY + iconRowHeight - item.height;
                    engine4heroes::Blit( item.icon, display, iconX + item.icon.x(), iconY + item.icon.y() );
                }
                for ( const auto & [image, at] : item.layers )
                    if ( image != nullptr )
                        engine4heroes::Blit( *image, display, cellX + ( cellWidth - item.width ) / 2 + at.x, dialogY + iconsY + iconRowHeight - item.height + at.y );
                drawLines( item.captionLines, cellX + ( cellWidth - item.captionWidth ) / 2, dialogY + captionsY, item.captionWidth );
                cellX += cellWidth + gap;
            }
            okayButton.draw( display );
            if ( question )
                cancelButton.draw( display );
            display.render();
        };

        redraw();
        if ( preview ) {
            engine4heroes::save( display, question ? "question-dialog-preview.png" : artifacts.empty() ? "materials-dialog-preview.png" : "artifact-dialog-preview.png" );
            engine4heroes::Copy( menuSnapshot, display );
            return false;
        }
        while ( eventHandler.HandleEvents( true, true ) ) {
            bool changed = false;
            if ( updateBackground && std::chrono::steady_clock::now() >= nextBackgroundFrame ) {
                engine4heroes::Copy( menuSnapshot, display );
                updateBackground();
                engine4heroes::Copy( display, menuSnapshot );
                nextBackgroundFrame = std::chrono::steady_clock::now() + std::chrono::milliseconds( 16 );
                changed = true;
            }
            const bool mouseDown = eventHandler.isMouseLeftButtonPressed();
            if ( mouseDown && !mouseWasDown
                 && ( eventHandler.isMouseLeftButtonPressedInArea( okayButton.area() )
                      || ( question && eventHandler.isMouseLeftButtonPressedInArea( cancelButton.area() ) ) ) )
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
            mouseWasDown = mouseDown;
            changed |= okayButton.setReleaseIndex( eventHandler.isMouseCursorPosInArea( okayButton.area() ) ? 1 : 3 );
            if ( question )
                changed |= cancelButton.setReleaseIndex( eventHandler.isMouseCursorPosInArea( cancelButton.area() ) ? 1 : 3 );
            if ( changed )
                redraw();
            okayButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( okayButton.area() ) );
            if ( question )
                cancelButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( cancelButton.area() ) );
            const bool okay = eventHandler.MouseClickLeft( okayButton.area() ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ENTER )
                              || ( !question && eventHandler.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) );
            const bool cancel = question && ( eventHandler.MouseClickLeft( cancelButton.area() ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) );
            if ( okay || cancel ) {
                engine4heroes::Copy( menuSnapshot, display );
                display.render();
                return okay;
            }
        }
        return false;
    }

    // Treasure chest choice (FUN_00475400 -> FUN_008C7260). The original dialog resource contains
    // the complete 404x457 frame, message scroll and two choice plaques.
    int32_t showChoiceDialog( const std::string & message, const std::vector<Game::AdventureChoice> & choices, const bool preview,
                              const std::function<void()> & updateBackground )
    {
        auto & display = engine4heroes::Display::instance();
        auto & eventHandler = LocalEvent::Get();
        // The message box moves (heroes4.exe t_basic_dialog; game_window_layer.h) - unless its caller keeps the
        // screen behind it alive itself.
        std::optional<Game::WindowLayer> windowLayer;
        if ( !updateBackground )
            windowLayer.emplace();

        engine4heroes::Image menuSnapshot;
        engine4heroes::Copy( display, menuSnapshot );

        constexpr int32_t dialogWidth = 404;
        constexpr int32_t dialogHeight = 457;
        const int32_t dialogX = ( display.width() - dialogWidth ) / 2;
        const int32_t dialogY = ( display.height() - dialogHeight ) / 2;
        const int32_t count = static_cast<int32_t>( choices.size() );
        const auto cellArea = [&]( const int32_t index ) { return engine4heroes::Rect{ dialogX + 50 + index * 154, dialogY + 196, 142, 190 }; };

        // Frame 1 is an empty layout marker, not the end of the sprite sequence.
        const auto & parchment = Assets::getImage( ImageId::LAYERS_DIALOG_TREASURE_CHEST, 0 );
        int32_t picked = 0;
        engine4heroes::Button okayButton{ ImageId::LAYERS_BUTTON_OK, 3, 2 };
        okayButton.setPosition( dialogX + 313, dialogY + 389 );
        bool mouseWasDown = false;
        auto nextBackgroundFrame = std::chrono::steady_clock::now();

        // The original chest uses 20px prompt lines and 14px caption lines. Other dialogs use
        // the text engine's tighter default spacing, so keep this layout local to the chest.
        const auto drawChoiceText = [&]( const std::string & value, const engine4heroes::FontType font,
                                         const engine4heroes::Rect & area, const int32_t lineHeight ) {
            std::istringstream words( value );
            std::string word;
            std::string line;
            int32_t y = area.y;
            while ( words >> word ) {
                const std::string candidate = line.empty() ? word : line + " " + word;
                if ( !line.empty() && engine4heroes::Text{ candidate, font }.rows( area.width ) > 1 ) {
                    engine4heroes::Text{ line, font }.draw( area.x, y, area.width, display );
                    y += lineHeight;
                    line = word;
                }
                else
                    line = candidate;
            }
            if ( !line.empty() )
                engine4heroes::Text{ line, font }.draw( area.x, y, area.width, display );
        };

        const auto redraw = [&]() {
            engine4heroes::Copy( menuSnapshot, display );
            engine4heroes::Blit( parchment, display, dialogX, dialogY );
            const engine4heroes::Text title{ "Treasure Chest", { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } };
            title.draw( dialogX + 111, dialogY + 17, 188, display );
            drawChoiceText( message, { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY },
                            { dialogX + 68, dialogY + 71, 268, 108 }, 20 );
            for ( int32_t i = 0; i < std::min( count, 2 ); ++i ) {
                const engine4heroes::Rect area = cellArea( i );
                const Game::AdventureChoice & choice = choices[static_cast<size_t>( i )];
                const bool pressed = eventHandler.isMouseLeftButtonPressedAndHeldInArea( area );
                const uint32_t iconFrame = i == 0 ? ( pressed ? 11 : ( picked == i ? 8 : 12 ) ) : ( pressed ? 6 : ( picked == i ? 3 : 7 ) );
                drawDialogPart( Assets::getImage( ImageId::LAYERS_DIALOG_TREASURE_CHEST, iconFrame ), dialogX, dialogY, display );
                const uint32_t frame = pressed ? 3 : ( picked == i ? 1 : 4 );
                drawDialogPart( Assets::getImage( ImageId::LAYERS_BUTTON_SKILL_FRAME, frame ), dialogX + 66 + i * 154, dialogY + 191, display );
                drawChoiceText( choice.description, { engine4heroes::FontSize::DIALOG_CAPTION, engine4heroes::FontColor::GRAY },
                                { dialogX + 67 + i * 155, dialogY + 313, 115, 62 }, 12 );
            }
            okayButton.draw( display );
            display.render();
        };

        redraw();
        if ( preview ) {
            engine4heroes::save( display, "choice-dialog-preview.png" );
            engine4heroes::Copy( menuSnapshot, display );
            return picked;
        }
        while ( eventHandler.HandleEvents( true, true ) ) {
            bool changed = false;
            if ( updateBackground && std::chrono::steady_clock::now() >= nextBackgroundFrame ) {
                engine4heroes::Copy( menuSnapshot, display );
                updateBackground();
                engine4heroes::Copy( display, menuSnapshot );
                nextBackgroundFrame = std::chrono::steady_clock::now() + std::chrono::milliseconds( 16 );
                changed = true;
            }
            for ( int32_t i = 0; i < count; ++i ) {
                if ( i != picked && eventHandler.MouseClickLeft( cellArea( i ) ) ) {
                    picked = i;
                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                    changed = true;
                }
            }
            if ( eventHandler.isKeyPressed( engine4heroes::Key::KEY_LEFT ) && picked > 0 ) {
                --picked;
                changed = true;
            }
            if ( eventHandler.isKeyPressed( engine4heroes::Key::KEY_RIGHT ) && picked + 1 < count ) {
                ++picked;
                changed = true;
            }
            const bool mouseDown = eventHandler.isMouseLeftButtonPressed();
            if ( mouseDown && !mouseWasDown && eventHandler.isMouseLeftButtonPressedInArea( okayButton.area() ) )
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
            changed |= mouseDown != mouseWasDown;
            mouseWasDown = mouseDown;
            changed |= okayButton.setReleaseIndex( eventHandler.isMouseCursorPosInArea( okayButton.area() ) ? 1 : 3 );
            if ( changed )
                redraw();
            okayButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( okayButton.area() ) );
            if ( eventHandler.MouseClickLeft( okayButton.area() ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) {
                engine4heroes::Copy( menuSnapshot, display );
                display.render();
                return picked;
            }
        }
        return picked;
    }

    enum class SavedGameDialogMode
    {
        Load,
        Save
    };

    std::optional<GameSave::State> showSavedGameDialog( const SavedGameDialogMode mode, const GameSave::State * stateToSave = nullptr,
                                                        const bool preview = false )
    {
        namespace fs = std::filesystem;
        const bool isSaveMode = mode == SavedGameDialogMode::Save;
        struct SaveEntry
        {
            std::string name;
            std::string date;
            fs::path path;
            fs::file_time_type modified{};
            bool placeholder{ false };
        };
        std::vector<SaveEntry> saves{ { isSaveMode ? "[New Save]" : "[Parent Folder]", "", {}, {}, true } };

        const auto appendDirectory = [&]( const fs::path & directory ) {
            std::error_code error;
            for ( const auto & entry : fs::directory_iterator( directory, error ) ) {
                if ( error || !entry.is_regular_file() || entry.path().extension() != ".h4s" )
                    continue;
                const auto fileTime = entry.last_write_time( error );
                if ( error ) {
                    error.clear();
                    continue;
                }
                const auto systemTime = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                    fileTime - fs::file_time_type::clock::now() + std::chrono::system_clock::now() );
                const std::time_t time = std::chrono::system_clock::to_time_t( systemTime );
                std::tm localTime{};
                localtime_s( &localTime, &time );
                std::ostringstream text;
                text << std::put_time( &localTime, "%m/%d/%y %H:%M" );

                const fs::path path = entry.path();
                const auto duplicate = std::find_if( saves.begin() + 1, saves.end(), [&path]( const SaveEntry & save ) {
                    return save.path.filename() == path.filename();
                } );
                if ( duplicate == saves.end() )
                    saves.push_back( { path.stem().string(), text.str(), path, fileTime, false } );
                else if ( fileTime > duplicate->modified )
                    *duplicate = { path.stem().string(), text.str(), path, fileTime, false };
            }
        };

        if ( isSaveMode )
            appendDirectory( GameSave::directory() );
        else {
            appendDirectory( GameSave::loadDirectory() );
            // Engine-authored saves live separately from the user's original Heroes IV files.
            // List both locations so a manual save can immediately be loaded from the main menu.
            if ( fs::path( GameSave::directory() ) != fs::path( GameSave::loadDirectory() ) )
                appendDirectory( GameSave::directory() );
        }
        // The original browser is chronological: the two autosaves naturally stay above older
        // manual saves, rather than being alphabetized as they were in the unfinished dialog.
        std::sort( saves.begin() + 1, saves.end(), []( const SaveEntry & a, const SaveEntry & b ) {
            if ( a.modified != b.modified )
                return a.modified > b.modified;
            return a.name < b.name;
        } );

        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        engine4heroes::Image snapshot;
        engine4heroes::Copy( display, snapshot );
        const auto & background = Assets::getImage( ImageId::LAYERS_LOAD_GAME, 0 );
        int32_t x = ( display.width() - background.width() ) / 2;
        int32_t y = ( display.height() - background.height() ) / 2;
        int32_t selected = 0, first = 0;
        const int32_t maxFirst = std::max( 0, static_cast<int32_t>( saves.size() ) - 11 );
        bool dragging = false, wasDown = false;
        engine4heroes::Point dragOffset;
        std::string saveName;
        size_t saveNameCursor = 0;

        const auto area = [&]( const uint32_t index ) {
            const auto & marker = Assets::getImage( ImageId::LAYERS_LOAD_GAME, index );
            return engine4heroes::Rect{ x + marker.x(), y + marker.y(), marker.width(), marker.height() };
        };
        const auto redraw = [&]() {
            engine4heroes::Copy( snapshot, display );
            engine4heroes::Blit( background, display, x, y );
            const auto titleArea = area( 17 );
            drawDialogTitle( isSaveMode ? "Save Game" : "Load Game", titleArea, display );
            for ( int32_t row = 0; row < 11 && first + row < static_cast<int32_t>( saves.size() ); ++row ) {
                const auto rowArea = area( 4 + row );
                const bool active = selected == first + row;
                if ( active ) {
                    // Tint both cell interiors while leaving the gold row and column dividers untouched.
                    for ( const uint32_t column : { 2U, 3U } ) {
                        const auto cell = area( column );
                        tintSavedGameSelection( display, { cell.x, rowArea.y, cell.width, rowArea.height } );
                    }
                }
                const auto color = active ? engine4heroes::FontColor::WHITE : engine4heroes::FontColor::GRAY;
                std::string shownName = saves[first + row].name;
                if ( isSaveMode && active ) {
                    if ( saveName.empty() ) {
                        shownName = saves[first + row].name;
                        if ( !preview )
                            shownName += '|';
                    }
                    else {
                        shownName = saveName;
                        if ( !preview )
                            shownName.insert( std::min( saveNameCursor, shownName.size() ), "|" );
                    }
                }
                const engine4heroes::Text name{ shownName, { engine4heroes::FontSize::LARGE, color } };
                const engine4heroes::Text date{ saves[first + row].date, { engine4heroes::FontSize::LARGE, color } };
                name.draw( rowArea.x, rowArea.y, display );
                date.draw( x + 523, rowArea.y, display );
            }
            const auto rail = area( 16 );
            const auto & middle = Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, 0 );
            tileDialogPart( middle, { rail.x, rail.y + 50, middle.width(), rail.height - 106 }, display );
            // The arrows look pressed while held (vertical_scroll: Up_ 4 Pressed / 5 Released, Down_ 1 / 2).
            const bool upHeld = events.isMouseLeftButtonPressedAndHeldInArea( { rail.x, rail.y, 39, 50 } );
            const bool downHeld = events.isMouseLeftButtonPressedAndHeldInArea( { rail.x, rail.y + rail.height - 56, 39, 56 } );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, upHeld ? 4 : 5 ), display, rail.x, rail.y );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, downHeld ? 1 : 2 ), display, rail.x, rail.y + rail.height - 56 );
            const int32_t thumbY = rail.y + 50 + ( maxFirst ? first * ( rail.height - 133 ) / maxFirst : 0 );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, 3 ), display, rail.x + 8, thumbY );
            for ( const uint32_t index : { 1U, 15U } ) {
                const auto rect = area( index );
                const bool enabled = index == 1 || ( isSaveMode ? !saveName.empty() : selected > 0 );
                const bool pressed = enabled && !dragging && events.isMouseLeftButtonPressedAndHeldInArea( rect );
                engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_LARGE_BUTTON, enabled ? ( pressed ? 2 : 4 ) : 0 ), display, rect.x, rect.y );
                const engine4heroes::Text label{ index == 1 ? "Cancel" : ( isSaveMode ? "Save" : "Load" ),
                                                 { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                label.draw( rect.x + ( pressed ? 2 : 0 ), rect.y + 11 + ( pressed ? 2 : 0 ), rect.width, display );
            }
            display.render();
        };
        redraw();
        if ( preview ) {
            engine4heroes::save( display, isSaveMode ? "save-game-preview.png" : "load-game-preview.png" );
            return {};
        }
        Game::ScrollInput listScroll; // the list's scroll bar
        while ( events.HandleEvents( true, true ) ) {
            const bool down = events.isMouseLeftButtonPressed();
            if ( down && !wasDown ) {
                if ( events.isMouseCursorPosInArea( { x, y, background.width(), 72 } ) ) {
                    dragging = true;
                    dragOffset = events.getMouseCursorPos() - engine4heroes::Point{ x, y };
                }
                else if ( events.isMouseCursorPosInArea( area( 1 ) )
                          || ( ( isSaveMode ? !saveName.empty() : selected > 0 ) && events.isMouseCursorPosInArea( area( 15 ) ) ) )
                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
            }
            if ( dragging && down ) {
                const auto mouse = events.getMouseCursorPos();
                x = std::clamp( mouse.x - dragOffset.x, 0, std::max( 0, display.width() - background.width() ) );
                y = std::clamp( mouse.y - dragOffset.y, 0, std::max( 0, display.height() - background.height() ) );
            }
            if ( !down ) dragging = false;
            // The list's scroll bar (heroes4.exe t_scrollbar): Up 50 px, Down 56 px, the 27 px thumb between.
            const auto rail = area( 16 );
            listScroll.setGeometry( { rail.x, rail.y, 39, 50 }, { rail.x, rail.y + rail.height - 56, 39, 56 }, { rail.x, rail.y + 50, 39, rail.height - 106 }, 27, true );
            listScroll.setRange( 0, maxFirst );
            listScroll.setValue( first );
            listScroll.handle( events );
            first = listScroll.value();
            if ( events.isMouseWheelUp() )
                first = std::max( 0, first - 1 );
            else if ( events.isMouseWheelDown() )
                first = std::min( maxFirst, first + 1 );
            for ( int32_t row = 0; row < 11 && first + row < static_cast<int32_t>( saves.size() ); ++row ) {
                const auto marker = area( 4 + row );
                if ( events.MouseClickLeft( { marker.x, marker.y - 2, 693, 34 } ) ) {
                    selected = first + row;
                    if ( isSaveMode ) {
                        saveName = selected > 0 ? saves[selected].name : std::string{};
                        saveNameCursor = saveName.size();
                    }
                }
            }
            if ( events.MouseClickLeft( area( 1 ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                engine4heroes::Copy( snapshot, display );
                display.render();
                return {};
            }

            if ( events.isKeyPressed( engine4heroes::Key::KEY_UP ) && selected > 0 ) {
                --selected;
                first = std::min( first, selected );
                if ( isSaveMode ) {
                    saveName = selected > 0 ? saves[selected].name : std::string{};
                    saveNameCursor = saveName.size();
                }
            }
            else if ( events.isKeyPressed( engine4heroes::Key::KEY_DOWN ) && selected + 1 < static_cast<int32_t>( saves.size() ) ) {
                ++selected;
                first = std::max( first, selected - 10 );
                if ( isSaveMode ) {
                    saveName = saves[selected].name;
                    saveNameCursor = saveName.size();
                }
            }

            if ( isSaveMode && events.isAnyKeyPressed() && !events.isKeyPressed( engine4heroes::Key::KEY_ENTER )
                 && !events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) && !events.isKeyPressed( engine4heroes::Key::KEY_UP )
                 && !events.isKeyPressed( engine4heroes::Key::KEY_DOWN ) ) {
                const std::string previousName = saveName;
                const size_t previousCursor = saveNameCursor;
                saveNameCursor = engine4heroes::InsertKeySym( saveName, saveNameCursor, events.getPressedKeyValue(), LocalEvent::getCurrentKeyModifiers() );
                const engine4heroes::Text candidate{ saveName, { engine4heroes::FontSize::LARGE, engine4heroes::FontColor::WHITE } };
                if ( saveName.size() > 64 || ( !saveName.empty() && candidate.width() > area( 2 ).width - 12 ) ) {
                    saveName = previousName;
                    saveNameCursor = previousCursor;
                }
            }

            const bool activate = events.MouseClickLeft( area( 15 ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER );
            if ( activate && ( isSaveMode ? !saveName.empty() : selected > 0 ) ) {
                if ( isSaveMode ) {
                    const bool overwriting = std::any_of( saves.begin() + 1, saves.end(), [&]( const SaveEntry & entry ) { return entry.name == saveName; } );
                    if ( overwriting && !showMessageDialog( "A saved game with this name already exists. Overwrite it?", true ) ) {
                        wasDown = down;
                        redraw();
                        continue;
                    }
                    if ( stateToSave != nullptr && GameSave::saveManual( saveName, *stateToSave ) ) {
                        engine4heroes::Copy( snapshot, display );
                        display.render();
                        return *stateToSave;
                    }
                    showMessageDialog( "Unable to save the game.", false );
                }
                else {
                    GameSave::State loaded;
                    if ( GameSave::loadFile( saves[selected].path.string(), loaded ) ) {
                        engine4heroes::Copy( snapshot, display );
                        display.render();
                        return loaded;
                    }
                    showMessageDialog( "Unable to load this saved game.", false );
                }
            }
            wasDown = down;
            redraw();
        }
        return {};
    }

    struct OptionsState
    {
        int32_t resolution{ 0 };
        int32_t armySpeed{ 1 };
        int32_t combatSpeed{ 1 };
        int32_t enemySpeed{ 5 };
        int32_t musicVolume{ 5 };
        int32_t soundVolume{ 5 };
        bool fullscreen{ false };
        bool quickCombat{ false };
        bool showCoordinates{ false };
        bool movementReminder{ true };
        bool showMovementPath{ true };
        bool showAnimations{ true };
        bool highFps{ false };
        bool vsync{ false };
    };

    void drawOptionText( const std::string & value, const int32_t x, const int32_t y, const int32_t width, engine4heroes::Image & output,
                         const engine4heroes::FontSize size = engine4heroes::FontSize::SMALL )
    {
        const engine4heroes::Text text{ value, { size, engine4heroes::FontColor::GRAY } };
        text.draw( x, y, width, output );
    }

    void drawOptionTextLeft( const std::string & value, const int32_t x, const int32_t y, engine4heroes::Image & output )
    {
        const engine4heroes::Text text{ value, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
        text.draw( x, y, output );
    }

    void drawCheckbox( const bool checked, const bool hovered, const int32_t x, const int32_t y, engine4heroes::Image & output,
                       const bool disabled = false )
    {
        // Frame 0 is disabled. The update archive orders the enabled frames
        // as hover empty/checked (1/2), then normal checked/empty (3/4).
        const uint32_t frame = disabled ? 0 : ( hovered ? ( checked ? 2 : 1 ) : ( checked ? 3 : 4 ) );
        engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_BUTTON_CHECKBOX, frame ), output, x, y );
    }

    void drawSlider( const int32_t value, const int32_t minimum, const int32_t maximum, const int32_t leftButtonFrame, const int32_t rightButtonFrame,
                     const int32_t x, const int32_t y, engine4heroes::Image & output )
    {
        engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, leftButtonFrame ), output, x, y );
        engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, 0 ), output, x + 52, y );
        engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, rightButtonFrame ), output, x + 147, y );
        const int32_t thumbX = x + 52 + ( std::clamp( value, minimum, maximum ) - minimum ) * 67 / ( maximum - minimum );
        engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, 4 ), output, thumbX, y + 2 );
    }

    // "Show:" column-filter popup opened from the scenario dialog's "Details" button. Okay commits
    // the checkbox state into scenarioColumnVisibility; Cancel/Escape discards edits made in this
    // session of the dialog. Human Players / Number of Allies have no corresponding column in the
    // scenario list yet, so toggling them is accepted but has no visible effect for now.
    void showScenarioColumnFilterDialog( const bool preview = false )
    {
        auto & display = engine4heroes::Display::instance();
        auto & eventHandler = LocalEvent::Get();

        engine4heroes::Image menuSnapshot;
        engine4heroes::Copy( display, menuSnapshot );

        constexpr int32_t dialogWidth = 420;
        constexpr int32_t dialogHeight = 530;
        int32_t dialogX = ( display.width() - dialogWidth ) / 2;
        int32_t dialogY = ( display.height() - dialogHeight ) / 2;

        struct FilterRow { const char * label; int32_t iconResource; uint32_t iconFrame; bool checked; };
        // Icon frames reused from the scenario list's own column headers (LAYERS_NEW_GAME) where a
        // matching icon already exists. Checked state is seeded from the persisted visibility so
        // reopening the dialog reflects whatever was last applied.
        std::array<FilterRow, 6> rows{ { { "Map Size", ImageId::LAYERS_NEW_GAME, 37, scenarioColumnVisibility.mapSize },
                                         { "Map Difficulty", ImageId::LAYERS_NEW_GAME, 12, scenarioColumnVisibility.difficulty },
                                         { "Number of Players", ImageId::LAYERS_NEW_GAME, 33, scenarioColumnVisibility.players },
                                         { "Human Players", ImageId::LAYERS_NEW_GAME, 15, scenarioColumnVisibility.humanPlayers },
                                         { "Number of Allies", ImageId::LAYERS_NEW_GAME, 2, scenarioColumnVisibility.allies },
                                         { "Map Type", ImageId::LAYERS_NEW_GAME, 30, scenarioColumnVisibility.mapType } } };

        bool dragging = false;
        engine4heroes::Point dragOffset;

        constexpr int32_t rowStartY = 90;
        constexpr int32_t rowHeight = 58;
        constexpr int32_t iconToCheckboxGap = 20;
        constexpr int32_t checkboxWidth = 26;
        constexpr int32_t checkboxToLabelGap = 14;
        constexpr int32_t buttonWidth = 166;
        constexpr int32_t buttonHeight = 40;

        // Center the icon+checkbox+label group as a block within the dialog, using the widest
        // label to size the block (rows were previously all left-hugging the dialog's edge).
        int32_t maxLabelWidth = 0;
        for ( const auto & row : rows )
            maxLabelWidth = std::max( maxLabelWidth, engine4heroes::Text{ row.label, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } }.width() );
        constexpr int32_t iconColumnWidth = 40;
        const int32_t groupWidth = iconColumnWidth + iconToCheckboxGap + checkboxWidth + checkboxToLabelGap + maxLabelWidth;
        const int32_t groupStartX = ( dialogWidth - groupWidth ) / 2;
        const int32_t rowIconCenterX = groupStartX + iconColumnWidth / 2;
        const int32_t rowCheckboxX = groupStartX + iconColumnWidth + iconToCheckboxGap;
        const int32_t rowLabelX = rowCheckboxX + checkboxWidth + checkboxToLabelGap;

        const auto redraw = [&]() {
            engine4heroes::Copy( menuSnapshot, display );
            drawGenericDialog( dialogX, dialogY, dialogWidth, dialogHeight, display );

            const engine4heroes::Text title{ "Show:", { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } };
            title.draw( dialogX + 28, dialogY + 24, display );

            for ( size_t i = 0; i < rows.size(); ++i ) {
                const int32_t rowY = dialogY + rowStartY + static_cast<int32_t>( i ) * rowHeight;
                const auto & icon = Assets::getImage( rows[i].iconResource, rows[i].iconFrame );
                engine4heroes::Blit( icon, display, dialogX + rowIconCenterX - icon.width() / 2, rowY + 16 - icon.height() / 2 );

                const engine4heroes::Rect checkboxArea{ dialogX + rowCheckboxX, rowY, checkboxWidth, 25 };
                drawCheckbox( rows[i].checked, eventHandler.isMouseCursorPosInArea( checkboxArea ), checkboxArea.x, checkboxArea.y, display );

                const engine4heroes::Text label{ rows[i].label, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                label.draw( dialogX + rowLabelX, rowY + 6, display );
            }

            // Rectangular text buttons, same style as the scenario dialog's own Cancel/Details/Next.
            const engine4heroes::Rect cancelArea{ dialogX + 28, dialogY + dialogHeight - buttonHeight - 25, buttonWidth, buttonHeight };
            const engine4heroes::Rect okayArea{ dialogX + dialogWidth - 28 - buttonWidth, dialogY + dialogHeight - buttonHeight - 25, buttonWidth, buttonHeight };
            for ( const auto & [area, label] : { std::pair{ cancelArea, "Cancel" }, std::pair{ okayArea, "Okay" } } ) {
                const bool pressed = eventHandler.isMouseLeftButtonPressedAndHeldInArea( area );
                engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_LARGE_BUTTON, pressed ? 2 : 4 ), display, area.x, area.y );
                const engine4heroes::Text text{ label, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                text.draw( area.x + ( pressed ? 2 : 0 ), area.y + 11 + ( pressed ? 2 : 0 ), area.width, display );
            }
            display.render();
        };

        redraw();
        if ( preview ) {
            engine4heroes::save( display, "scenario-filter-preview.png" );
            return;
        }
        while ( eventHandler.HandleEvents( true, true ) ) {
            const engine4heroes::Rect cancelArea{ dialogX + 28, dialogY + dialogHeight - buttonHeight - 25, buttonWidth, buttonHeight };
            const engine4heroes::Rect okayArea{ dialogX + dialogWidth - 28 - buttonWidth, dialogY + dialogHeight - buttonHeight - 25, buttonWidth, buttonHeight };

            const engine4heroes::Rect dragArea{ dialogX + 8, dialogY + 8, dialogWidth - 16, 51 };
            if ( !dragging && eventHandler.isMouseLeftButtonPressedInArea( dragArea ) ) {
                dragging = true;
                dragOffset = eventHandler.getMouseCursorPos() - engine4heroes::Point{ dialogX, dialogY };
            }
            if ( dragging && eventHandler.hasMouseMoved() ) {
                const auto mouse = eventHandler.getMouseCursorPos();
                dialogX = std::clamp( mouse.x - dragOffset.x, 0, display.width() - dialogWidth );
                dialogY = std::clamp( mouse.y - dragOffset.y, 0, display.height() - dialogHeight );
            }
            if ( eventHandler.isMouseLeftButtonReleased() )
                dragging = false;

            bool rowsChanged = false;
            for ( size_t i = 0; i < rows.size(); ++i ) {
                const int32_t rowY = dialogY + rowStartY + static_cast<int32_t>( i ) * rowHeight;
                if ( eventHandler.MouseClickLeft( { dialogX + rowCheckboxX, rowY, 26, 25 } ) ) {
                    rows[i].checked = !rows[i].checked;
                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                    rowsChanged = true;
                }
            }

            if ( eventHandler.MouseClickLeft( cancelArea ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                engine4heroes::Copy( menuSnapshot, display );
                display.render();
                return;
            }
            if ( eventHandler.MouseClickLeft( okayArea ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) {
                scenarioColumnVisibility.mapSize = rows[0].checked;
                scenarioColumnVisibility.difficulty = rows[1].checked;
                scenarioColumnVisibility.players = rows[2].checked;
                scenarioColumnVisibility.humanPlayers = rows[3].checked;
                scenarioColumnVisibility.allies = rows[4].checked;
                scenarioColumnVisibility.mapType = rows[5].checked;
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                engine4heroes::Copy( menuSnapshot, display );
                display.render();
                return;
            }
            redraw();
        }
    }

    bool showOptionsDialog( const bool preview = false, const std::function<void()> & updateBackground = {} )
    {
        auto & display = engine4heroes::Display::instance();
        auto & eventHandler = LocalEvent::Get();
        auto & conf = Configuration::instance();

        engine4heroes::Image menuSnapshot;
        engine4heroes::Copy( display, menuSnapshot );

        constexpr int32_t dialogWidth = 700;
        constexpr int32_t dialogHeight = 560;
        int32_t dialogX = ( display.width() - dialogWidth ) / 2;
        int32_t dialogY = ( display.height() - dialogHeight ) / 2;

        const auto & currentResolution = conf.getResolutionInfo();
        OptionsState state;
        const std::array<engine4heroes::ResolutionInfo, 6> resolutions{ { { 800, 600 },
                                                                            { 1024, 768 },
                                                                            { 1280, 1024 },
                                                                            // The original menu has 1280x1024 as its largest logical canvas.
                                                                            // Render that canvas and let SDL scale it to the selected display mode.
                                                                            { 1280, 1024, 1920, 1080 },
                                                                            { 1280, 1024, 2560, 1440 },
                                                                            { 1280, 1024, 3840, 2160 } } };
        state.resolution = 0;
        for ( size_t i = 0; i < resolutions.size(); ++i ) {
            if ( currentResolution.screenWidth == resolutions[i].screenWidth && currentResolution.screenHeight == resolutions[i].screenHeight ) {
                state.resolution = static_cast<int32_t>( i );
                break;
            }
        }
        // FHD through 4K are reserved until the high-resolution UI is ready.
        // Keep the entries visible in the original two-column layout, but make
        // the options unavailable and fall back to the largest supported mode.
        constexpr size_t firstDisabledResolution = 3;
        if ( state.resolution >= static_cast<int32_t>( firstDisabledResolution ) )
            state.resolution = static_cast<int32_t>( firstDisabledResolution - 1 );
        state.armySpeed = conf.getArmySpeed();
        state.combatSpeed = conf.getCombatSpeed();
        state.enemySpeed = conf.getEnemySpeed();
        state.musicVolume = conf.getMusicVolume();
        state.soundVolume = conf.getSoundVolume();
        state.fullscreen = conf.isFullScreen();
        state.quickCombat = conf.isQuickCombatEnabled();
        state.showCoordinates = conf.isShowCoordinatesEnabled();
        state.movementReminder = conf.isMovementReminderEnabled();
        state.showMovementPath = conf.isShowMovementPathEnabled();
        state.showAnimations = conf.isShowAnimationsEnabled();
        state.highFps = conf.isHighFpsEnabled();
        state.vsync = conf.isVSyncEnabled();

        engine4heroes::Button cancelButton{ ImageId::LAYERS_BUTTON_CANCEL, 3, 2 };
        engine4heroes::Button okayButton{ ImageId::LAYERS_BUTTON_OK, 3, 2 };
        bool dragging = false;
        bool mouseWasDown = false;
        // The five sliders' mouse handling (heroes4.exe t_scrollbar): army, combat, enemy speed, music, effects volume.
        std::array<Game::ScrollInput, 5> scrolls;
        engine4heroes::Point dragOffset;
        auto nextBackgroundFrame = std::chrono::steady_clock::now();
        const auto refreshBackground = [&]() {
            if ( !updateBackground || std::chrono::steady_clock::now() < nextBackgroundFrame )
                return false;
            engine4heroes::Copy( menuSnapshot, display );
            updateBackground();
            engine4heroes::Copy( display, menuSnapshot );
            nextBackgroundFrame = std::chrono::steady_clock::now() + std::chrono::milliseconds( 16 );
            return true;
        };

        const auto redraw = [&]() {
            engine4heroes::Copy( menuSnapshot, display );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_DIALOG_OPTIONS, 34 ), display, dialogX, dialogY );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_DIALOG_OPTIONS, 12 ), display, dialogX, dialogY );

            drawOptionText( "Game Settings", dialogX + 193, dialogY + 11, 324, display, engine4heroes::FontSize::NORMAL );
            drawOptionText( "Screen Resolution", dialogX + 107, dialogY + 55, 197, display, engine4heroes::FontSize::NORMAL );
            drawOptionText( "Options", dialogX + 402, dialogY + 55, 194, display, engine4heroes::FontSize::NORMAL );

            constexpr std::array<const char *, 6> resolutionLabels{ "800 x 600", "1024 x 768", "1280 x 1024", "1920 x 1080", "2560 x 1440", "3840 x 2160" };
            constexpr std::array<int32_t, 6> resolutionX{ 100, 100, 100, 216, 216, 216 };
            constexpr std::array<int32_t, 6> resolutionY{ 91, 123, 155, 91, 123, 155 };
            for ( size_t i = 0; i < resolutionLabels.size(); ++i ) {
                drawCheckbox( state.resolution == static_cast<int32_t>( i ),
                              i < firstDisabledResolution && eventHandler.isMouseCursorPosInArea( { dialogX + resolutionX[i], dialogY + resolutionY[i], 26, 25 } ),
                              dialogX + resolutionX[i], dialogY + resolutionY[i], display, i >= firstDisabledResolution );
                drawOptionTextLeft( resolutionLabels[i], dialogX + resolutionX[i] + 42, dialogY + resolutionY[i] + 8, display );
            }
            drawCheckbox( state.fullscreen, eventHandler.isMouseCursorPosInArea( { dialogX + 158, dialogY + 187, 26, 25 } ), dialogX + 158, dialogY + 187, display );
            drawOptionTextLeft( "Full Screen", dialogX + 200, dialogY + 195, display );

            const std::array<std::pair<const char *, bool>, 5> toggles{ { { "Quick Combat", state.quickCombat },
                                                                            { "Show Coordinates", state.showCoordinates },
                                                                            { "Movement Reminder", state.movementReminder },
                                                                            { "Show Movement Path", state.showMovementPath },
                                                                            { "Show Animations", state.showAnimations } } };
            constexpr std::array<int32_t, 5> toggleY{ 100, 140, 177, 214, 253 };
            // Quick Combat has nothing to act on yet (no combat): greyed out, like the reserved
            // resolutions, until it does (UI.md 2b). Movement Reminder works since End Turn and
            // movement points (ADVENTURE_MAP.md 49).
            constexpr std::array<bool, 5> toggleDisabled{ false, false, false, false, false };
            for ( size_t i = 0; i < toggles.size(); ++i ) {
                drawCheckbox( toggles[i].second && !toggleDisabled[i],
                              !toggleDisabled[i] && eventHandler.isMouseCursorPosInArea( { dialogX + 377, dialogY + toggleY[i], 26, 25 } ), dialogX + 377,
                              dialogY + toggleY[i], display, toggleDisabled[i] );
                drawOptionTextLeft( toggles[i].first, dialogX + 417, dialogY + toggleY[i] + 8, display );
            }
            drawCheckbox( state.highFps, eventHandler.isMouseCursorPosInArea( { dialogX + 377, dialogY + 290, 26, 25 } ), dialogX + 377,
                          dialogY + 290, display );
            drawOptionTextLeft( "High FPS", dialogX + 417, dialogY + 298, display );
            // VSync shares the High FPS row: the Options column has no room for a seventh.
            drawCheckbox( state.vsync, eventHandler.isMouseCursorPosInArea( { dialogX + 510, dialogY + 290, 26, 25 } ), dialogX + 510,
                          dialogY + 290, display );
            drawOptionTextLeft( "VSync", dialogX + 550, dialogY + 298, display );

            const auto drawSpeed = [&]( const size_t index, const char * label, const int32_t value, const int32_t minimum, const int32_t maximum, const int32_t titleX, const int32_t titleY,
                                        const int32_t sliderX, const int32_t sliderY ) {
                drawOptionTextLeft( label, dialogX + titleX + 12, dialogY + titleY + 7, display );
                drawOptionTextLeft( std::to_string( value ), dialogX + titleX + 165, dialogY + titleY + 7, display );
                // horizontal_scroll: Up_ 7 Released, 6 Pressed, 5 Disabled; Down_ 3, 2, 1 (5 and 1 are the grey
                // disabled arrows): pressed while held, disabled at their end of the range.
                const int32_t leftButtonFrame = value <= minimum ? 5 : scrolls[index].pressedArrow( eventHandler ) < 0 ? 6 : 7;
                const int32_t rightButtonFrame = value >= maximum ? 1 : scrolls[index].pressedArrow( eventHandler ) > 0 ? 2 : 3;
                drawSlider( value, minimum, maximum, leftButtonFrame, rightButtonFrame, dialogX + sliderX, dialogY + sliderY, display );
            };
            drawSpeed( 0, "Army Speed", state.armySpeed, -2, 6, 111, 237, 110, 270 );
            drawSpeed( 1, "Combat Speed", state.combatSpeed, -2, 6, 113, 323, 110, 355 );
            drawSpeed( 2, "Enemy Speed", state.enemySpeed, -2, 5, 110, 409, 110, 441 );
            drawSpeed( 3, "Music Volume", state.musicVolume, 0, 100, 403, 322, 399, 355 );
            drawSpeed( 4, "Effects Volume", state.soundVolume, 0, 100, 399, 408, 399, 443 );

            cancelButton.setPosition( dialogX + 29, dialogY + 488 );
            okayButton.setPosition( dialogX + 595, dialogY + 488 );
            cancelButton.draw( display );
            okayButton.draw( display );
            display.render();
        };

        redraw();
        if ( preview ) {
            engine4heroes::save( display, "options-popup-preview.png" );
            return false;
        }
        while ( eventHandler.HandleEvents( true, true ) ) {
            const bool backgroundChanged = refreshBackground();
            const bool mouseDown = eventHandler.isMouseLeftButtonPressed();
            if ( mouseDown && !mouseWasDown ) {
                const auto mouse = eventHandler.getMouseCursorPos();
                // The sliders play their own sound (Game::ScrollInput, on an arrow press).
                const std::array<engine4heroes::Rect, 13> controls{ { { dialogX + 100, dialogY + 91, 29, 29 },
                                                                        { dialogX + 100, dialogY + 123, 29, 29 },
                                                                        { dialogX + 100, dialogY + 155, 29, 29 },
                                                                        { dialogX + 216, dialogY + 91, 29, 29 },
                                                                        { dialogX + 216, dialogY + 123, 29, 29 },
                                                                        { dialogX + 216, dialogY + 155, 29, 29 },
                                                                        { dialogX + 158, dialogY + 187, 29, 29 },
                                                                        { dialogX + 377, dialogY + 100, 29, 29 },
                                                                        { dialogX + 377, dialogY + 140, 29, 29 },
                                                                        { dialogX + 377, dialogY + 177, 29, 29 },
                                                                        { dialogX + 377, dialogY + 214, 29, 29 },
                                                                        { dialogX + 377, dialogY + 253, 29, 29 },
                                                                        { dialogX + 377, dialogY + 290, 29, 29 } } };
                const bool isControl = std::any_of( controls.begin(), controls.end(), [&mouse]( const engine4heroes::Rect & area ) { return area & mouse; } )
                                       || eventHandler.isMouseCursorPosInArea( cancelButton.area() ) || eventHandler.isMouseCursorPosInArea( okayButton.area() );
                if ( isControl )
                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
            }
            const bool mouseButtonStateChanged = mouseDown != mouseWasDown;
            mouseWasDown = mouseDown;

            const engine4heroes::Rect dragArea{ dialogX + 170, dialogY + 4, 360, 42 };
            if ( !dragging && eventHandler.isMouseLeftButtonPressedInArea( dragArea ) ) {
                dragging = true;
                dragOffset = eventHandler.getMouseCursorPos() - engine4heroes::Point{ dialogX, dialogY };
            }
            if ( dragging && eventHandler.hasMouseMoved() ) {
                const auto mouse = eventHandler.getMouseCursorPos();
                dialogX = std::clamp( mouse.x - dragOffset.x, 0, display.width() - dialogWidth );
                dialogY = std::clamp( mouse.y - dragOffset.y, 0, display.height() - dialogHeight );
                redraw();
            }
            if ( eventHandler.isMouseLeftButtonReleased() )
                dragging = false;

            // Press/release must redraw even with a stationary cursor and unchanged value.
            bool changed = eventHandler.hasMouseMoved() || mouseButtonStateChanged;
            constexpr std::array<int32_t, 6> resolutionX{ 100, 100, 100, 216, 216, 216 };
            constexpr std::array<int32_t, 6> resolutionY{ 91, 123, 155, 91, 123, 155 };
            for ( size_t i = 0; i < firstDisabledResolution; ++i ) {
                if ( eventHandler.MouseClickLeft( { dialogX + resolutionX[i], dialogY + resolutionY[i], 29, 29 } ) ) {
                    state.resolution = static_cast<int32_t>( i );
                    changed = true;
                }
            }
            const auto toggle = [&]( const engine4heroes::Rect & area, bool & value ) {
                if ( eventHandler.MouseClickLeft( area ) ) {
                    value = !value;
                    changed = true;
                }
            };
            toggle( { dialogX + 158, dialogY + 187, 166, 29 }, state.fullscreen );
            toggle( { dialogX + 377, dialogY + 100, 269, 29 }, state.quickCombat ); // C14b: Quick Combat works since C14
            toggle( { dialogX + 377, dialogY + 140, 269, 29 }, state.showCoordinates );
            toggle( { dialogX + 377, dialogY + 177, 269, 29 }, state.movementReminder );
            toggle( { dialogX + 377, dialogY + 214, 269, 29 }, state.showMovementPath );
            toggle( { dialogX + 377, dialogY + 253, 269, 29 }, state.showAnimations );
            toggle( { dialogX + 377, dialogY + 290, 125, 29 }, state.highFps );
            toggle( { dialogX + 510, dialogY + 290, 136, 29 }, state.vsync );

            // Each slider: its left arrow (52 px), the 95 px track with the 28 px thumb, its right arrow (56 px).
            const auto updateSliderButtons = [&]( const size_t index, const engine4heroes::Rect & sliderArea, int32_t & value, const int32_t minimum,
                                                  const int32_t maximum ) {
                Game::ScrollInput & scroll = scrolls[index];
                scroll.setGeometry( { sliderArea.x, sliderArea.y, 52, sliderArea.height }, { sliderArea.x + 147, sliderArea.y, 56, sliderArea.height },
                                    { sliderArea.x + 52, sliderArea.y, 95, sliderArea.height }, 28, false );
                scroll.setRange( minimum, maximum );
                scroll.setValue( value );
                if ( scroll.handle( eventHandler, &changed ) ) {
                    value = scroll.value();
                    changed = true;
                }
            };
            updateSliderButtons( 0, { dialogX + 110, dialogY + 270, 203, 41 }, state.armySpeed, -2, 6 );
            updateSliderButtons( 1, { dialogX + 110, dialogY + 355, 203, 41 }, state.combatSpeed, -2, 6 );
            updateSliderButtons( 2, { dialogX + 110, dialogY + 441, 203, 41 }, state.enemySpeed, -2, 5 );
            const int32_t previousMusicVolume = state.musicVolume;
            const int32_t previousSoundVolume = state.soundVolume;
            updateSliderButtons( 3, { dialogX + 399, dialogY + 355, 203, 41 }, state.musicVolume, 0, 100 );
            updateSliderButtons( 4, { dialogX + 399, dialogY + 443, 203, 41 }, state.soundVolume, 0, 100 );
            if ( state.musicVolume != previousMusicVolume )
                Music::setVolume( state.musicVolume );
            if ( state.soundVolume != previousSoundVolume )
                Mixer::setVolume( state.soundVolume );

            const bool hoverChanged = cancelButton.setReleaseIndex( !dragging && eventHandler.isMouseCursorPosInArea( cancelButton.area() ) ? 1 : 3 )
                                      | okayButton.setReleaseIndex( !dragging && eventHandler.isMouseCursorPosInArea( okayButton.area() ) ? 1 : 3 );
            if ( changed || hoverChanged || backgroundChanged )
                redraw();
            cancelButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( cancelButton.area() ) );
            okayButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( okayButton.area() ) );

            if ( eventHandler.MouseClickLeft( cancelButton.area() ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                Music::setVolume( conf.getMusicVolume() );
                Mixer::setVolume( conf.getSoundVolume() );
                engine4heroes::Copy( menuSnapshot, display );
                display.render();
                return false;
            }
            if ( eventHandler.MouseClickLeft( okayButton.area() ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) {
                conf.setArmySpeed( state.armySpeed );
                conf.setCombatSpeed( state.combatSpeed );
                conf.setEnemySpeed( state.enemySpeed );
                conf.setMusicVolume( state.musicVolume );
                conf.setSoundVolume( state.soundVolume );
                conf.setQuickCombat( state.quickCombat );
                conf.setShowCoordinates( state.showCoordinates );
                conf.setMovementReminder( state.movementReminder );
                conf.setShowMovementPath( state.showMovementPath );
                conf.setShowAnimations( state.showAnimations );
                conf.setHighFps( state.highFps );
                conf.setVSync( state.vsync );
                Mixer::setVolume( state.soundVolume );
                Music::setVolume( state.musicVolume );
                conf.setFullScreen( state.fullscreen );
                conf.setResolutionInfo( resolutions[state.resolution] );
                conf.save();
                display.setResolution( resolutions[state.resolution] );
                return true;
            }
        }
        return false;
    }

    // Returns the selected row, or -1 when the scroll menu is dismissed.
    int32_t showOptionsScrollMenu( const engine4heroes::Rect & optionsButtonArea, const bool preview = false )
    {
        auto & display = engine4heroes::Display::instance();
        auto & eventHandler = LocalEvent::Get();
        engine4heroes::Image menuSnapshot;
        engine4heroes::Copy( display, menuSnapshot );

        constexpr int32_t menuWidth = 212;
        constexpr int32_t scrollBodyHeight = 150;
        constexpr int32_t scrollBottomY = 102 + scrollBodyHeight;
        constexpr int32_t menuHeight = scrollBottomY + 43 + 23;
        const int32_t menuX = std::clamp( optionsButtonArea.x - menuWidth + 18, 0, display.width() - menuWidth );
        const int32_t menuY = std::clamp( optionsButtonArea.y - 80, 0, display.height() - menuHeight );
        const auto & top = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 17 );
        const auto & body = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 0 );
        const auto & bodyPaper = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 14 );
        const auto & bodyLeft = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 13 );
        const auto & bodyRight = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 15 );

        const auto drawScroll = [&]( const int32_t visibleHeight, const int32_t hoveredRow, const bool finalFrame ) {
            engine4heroes::Copy( menuSnapshot, display );
            engine4heroes::Blit( top, display, menuX, menuY );
            if ( visibleHeight > 0 ) {
                const int32_t clippedHeight = std::min( visibleHeight, scrollBodyHeight );
                engine4heroes::Blit( bodyPaper, 0, 0, display, menuX + 6, menuY + 102, bodyPaper.width(), clippedHeight );
                engine4heroes::Blit( bodyLeft, 0, 0, display, menuX + 6, menuY + 102, bodyLeft.width(), clippedHeight );
                engine4heroes::Blit( bodyRight, 0, 0, display, menuX + 186, menuY + 102, bodyRight.width(), clippedHeight );
                engine4heroes::Blit( body, 0, 0, display, menuX + 21, menuY + 102, body.width(), std::min( visibleHeight, body.height() ) );
                if ( finalFrame ) {
                    // Continue the full-width paper behind the open center of
                    // the bottom ornament, with a margin above the final curl.
                    engine4heroes::Blit( bodyPaper, 0, scrollBodyHeight - 45, display, menuX + 6, menuY + scrollBottomY, bodyPaper.width(), 45 );
                    engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 1 ), display, menuX + 26, menuY + scrollBottomY );
                    engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 12 ), display, menuX + 8, menuY + scrollBottomY + 43 );
                }
                else {
                    const int32_t frame = 12 - std::clamp( visibleHeight * 9 / scrollBodyHeight, 0, 9 );
                    const auto & roll = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, frame );
                    engine4heroes::Blit( roll, display, menuX + 7, menuY + 94 + visibleHeight );
                }
            }

            if ( finalFrame ) {
                constexpr std::array<int32_t, 4> rowY{ 112, 139, 166, 215 };
                constexpr std::array<int32_t, 4> rowHeight{ 24, 24, 45, 24 };
                if ( hoveredRow >= 0 ) {
                    engine4heroes::Image highlight;
                    highlight.resize( 132, rowHeight[hoveredRow] );
                    // R and B swapped from the original 0xFF555AA7 - that value was tuned to
                    // *display* as blue/purple back when the live-rendering pipeline had a real
                    // R/B channel-swap bug (now fixed - see project history), so it displayed
                    // correctly by accident. With the actual bug fixed, the same raw value now
                    // renders as its true color (a reddish-brown) instead - swapping R and B here
                    // restores the intended blue/purple highlight.
                    highlight.fill( 0xFFA75A55 );
                    engine4heroes::Blit( highlight, display, menuX + 38, menuY + rowY[hoveredRow] );
                }
                const auto drawEntry = [&]( const char * label, const int32_t row, const int32_t y ) {
                    const engine4heroes::Text text{ label, { engine4heroes::FontSize::NORMAL,
                                                             hoveredRow == row ? engine4heroes::FontColor::WHITE : engine4heroes::FontColor::GRAY } };
                    text.draw( menuX + 40, menuY + y, display );
                };
                drawEntry( "Game Settings", 0, 114 );
                drawEntry( "High Scores", 1, 141 );
                drawEntry( "Replay", 2, 166 );
                drawEntry( "Cinematic", 2, 187 );
                drawEntry( "Credits", 3, 217 );
            }
            display.render();
        };

        // The original menu unfurls from the ornamental top roll.
        constexpr int32_t animationFrames = 11;
        const bool showAnimations = Configuration::instance().isShowAnimationsEnabled();
        if ( showAnimations ) {
            for ( int32_t frame = 0; frame <= animationFrames; ++frame ) {
                // Keep processing mouse motion while the animation owns the main
                // loop. This is required for the software-rendered cursor, whose
                // position is updated by HandleEvents().
                eventHandler.HandleEvents( false, true );
                drawScroll( scrollBodyHeight * frame / animationFrames, -1, frame == animationFrames );
                std::this_thread::sleep_for( std::chrono::milliseconds( 18 ) );
            }
        }
        else
            drawScroll( scrollBodyHeight, -1, true );
        if ( preview ) {
            drawScroll( scrollBodyHeight, 2, true );
            engine4heroes::save( display, "options-scroll-menu-preview.png" );
            return -1;
        }

        int32_t hoveredRow = -1;
        while ( eventHandler.HandleEvents( true, true ) ) {
            const auto mouse = eventHandler.getMouseCursorPos();
            const engine4heroes::Rect rowsArea{ menuX + 38, menuY + 112, 132, 127 };
            const auto isInside = [&mouse]( const engine4heroes::Rect & area ) {
                return mouse.x >= area.x && mouse.y >= area.y && mouse.x < area.x + area.width && mouse.y < area.y + area.height;
            };
            int32_t nextHovered = -1;
            if ( isInside( rowsArea ) ) {
                const int32_t relativeY = mouse.y - rowsArea.y;
                nextHovered = relativeY < 27 ? 0 : ( relativeY < 54 ? 1 : ( relativeY < 103 ? 2 : 3 ) );
            }
            if ( nextHovered != hoveredRow ) {
                hoveredRow = nextHovered;
                drawScroll( scrollBodyHeight, hoveredRow, true );
            }

            int32_t result = -2;
            constexpr std::array<int32_t, 4> hitY{ 0, 27, 54, 103 };
            constexpr std::array<int32_t, 4> hitHeight{ 24, 24, 45, 24 };
            if ( hoveredRow >= 0
                 && eventHandler.MouseClickLeft( { rowsArea.x, rowsArea.y + hitY[hoveredRow], rowsArea.width, hitHeight[hoveredRow] } ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                result = hoveredRow;
            }
            else if ( eventHandler.isKeyPressed( engine4heroes::Key::KEY_ESCAPE )
                      || ( eventHandler.MouseClickLeft() && !isInside( { menuX, menuY, menuWidth, menuHeight } ) ) ) {
                result = -1;
            }

            if ( result != -2 ) {
                if ( showAnimations ) {
                    for ( int32_t frame = animationFrames - 1; frame >= 0; --frame ) {
                        eventHandler.HandleEvents( false, true );
                        drawScroll( scrollBodyHeight * frame / animationFrames, -1, false );
                        std::this_thread::sleep_for( std::chrono::milliseconds( 14 ) );
                    }
                }
                engine4heroes::Copy( menuSnapshot, display );
                display.render();
                return result;
            }
        }
        return -1;
    }

    int32_t showNewGameScrollMenu( const engine4heroes::Rect & buttonArea )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        engine4heroes::Image snapshot;
        engine4heroes::Copy( display, snapshot );
        constexpr int32_t width = 212, bodyHeight = 145, bottomY = 102 + bodyHeight, height = bottomY + 66;
        const int32_t x = std::clamp( buttonArea.x - width + 18, 0, display.width() - width );
        const int32_t y = std::clamp( buttonArea.y - 80, 0, display.height() - height );
        const auto & top = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 17 );
        const auto & paper = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 14 );
        const auto & left = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 13 );
        const auto & right = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 15 );
        const auto & center = Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 0 );
        const auto draw = [&]( const int32_t visible, const int32_t hovered, const bool complete ) {
            engine4heroes::Copy( snapshot, display );
            engine4heroes::Blit( top, display, x, y );
            if ( visible > 0 ) {
                const int32_t clipped = std::min( visible, bodyHeight );
                engine4heroes::Blit( paper, 0, 0, display, x + 6, y + 102, paper.width(), clipped );
                engine4heroes::Blit( left, 0, 0, display, x + 6, y + 102, left.width(), clipped );
                engine4heroes::Blit( right, 0, 0, display, x + 186, y + 102, right.width(), clipped );
                engine4heroes::Blit( center, 0, 0, display, x + 21, y + 102, center.width(), std::min( visible, center.height() ) );
                if ( complete ) {
                    engine4heroes::Blit( paper, 0, bodyHeight - 45, display, x + 6, y + bottomY, paper.width(), 45 );
                    engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 1 ), display, x + 26, y + bottomY );
                    engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, 12 ), display, x + 8, y + bottomY + 43 );
                }
                else {
                    const int32_t frame = 12 - std::clamp( visible * 9 / bodyHeight, 0, 9 );
                    engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_DIALOG_SCROLL_MENU, frame ), display, x + 7, y + 94 + visible );
                }
            }
            if ( complete ) {
                constexpr std::array<int32_t, 3> rowY{ 112, 139, 190 };
                constexpr std::array<int32_t, 3> rowHeight{ 24, 48, 24 };
                if ( hovered >= 0 ) {
                    engine4heroes::Image highlight;
                    highlight.resize( 132, rowHeight[hovered] );
                    // R and B swapped from the original 0xFF555AA7 - that value was tuned to
                    // *display* as blue/purple back when the live-rendering pipeline had a real
                    // R/B channel-swap bug (now fixed - see project history), so it displayed
                    // correctly by accident. With the actual bug fixed, the same raw value now
                    // renders as its true color (a reddish-brown) instead - swapping R and B here
                    // restores the intended blue/purple highlight.
                    highlight.fill( 0xFFA75A55 );
                    engine4heroes::Blit( highlight, display, x + 38, y + rowY[hovered] );
                }
                const auto entry = [&]( const char * text, const int32_t row, const int32_t offsetY ) {
                    const engine4heroes::Text label{ text, { engine4heroes::FontSize::NORMAL, hovered == row ? engine4heroes::FontColor::WHITE : engine4heroes::FontColor::GRAY } };
                    label.draw( x + 40, y + offsetY, display );
                };
                entry( "Scenarios", 0, 114 );
                entry( "Heroes IV", 1, 141 );
                entry( "Campaign", 1, 163 );
                entry( "Tutorial", 2, 192 );
            }
            display.render();
        };
        constexpr int32_t frames = 11;
        const bool showAnimations = Configuration::instance().isShowAnimationsEnabled();
        if ( showAnimations ) {
            for ( int32_t frame = 0; frame <= frames; ++frame ) {
                // The submenu animation temporarily replaces the regular event
                // loop, so pump it here to keep the software cursor responsive.
                events.HandleEvents( false, true );
                draw( bodyHeight * frame / frames, -1, frame == frames );
                std::this_thread::sleep_for( std::chrono::milliseconds( 18 ) );
            }
        }
        else
            draw( bodyHeight, -1, true );
        int32_t hovered = -1;
        constexpr std::array<int32_t, 3> rowY{ 112, 139, 190 };
        constexpr std::array<int32_t, 3> rowHeight{ 24, 48, 24 };
        while ( events.HandleEvents( true, true ) ) {
            const auto mouse = events.getMouseCursorPos();
            int32_t next = -1;
            for ( size_t row = 0; row < rowY.size(); ++row ) {
                if ( engine4heroes::Rect{ x + 38, y + rowY[row], 132, rowHeight[row] } & mouse ) { next = static_cast<int32_t>( row ); break; }
            }
            if ( next != hovered ) { hovered = next; draw( bodyHeight, hovered, true ); }
            int32_t result = -2;
            if ( hovered >= 0 && events.MouseClickLeft( { x + 38, y + rowY[hovered], 132, rowHeight[hovered] } ) ) { AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON ); result = hovered; }
            else if ( events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) || ( events.MouseClickLeft() && !( engine4heroes::Rect{ x, y, width, height } & mouse ) ) ) result = -1;
            if ( result != -2 ) {
                if ( showAnimations ) {
                    for ( int32_t frame = frames - 1; frame >= 0; --frame ) {
                        events.HandleEvents( false, true );
                        draw( bodyHeight * frame / frames, -1, false );
                        std::this_thread::sleep_for( std::chrono::milliseconds( 14 ) );
                    }
                }
                engine4heroes::Copy( snapshot, display );
                display.render();
                return result;
            }
        }
        return -1;
    }

    struct ScenarioInfo
    {
        std::string title;
        std::string description;
        std::string mapSize{ "?" };
        uint16_t dimension{};
        uint8_t difficulty{ 255 };
        uint8_t players{};
        uint8_t humanPlayers{};
        uint8_t allies{};
        uint8_t version{ 255 };
        bool valid{};

        // What the setup screen needs (UI.md 2a): the header's player list, which team each
        // colour is on (-1 when no team mask names it) and the custom victory/loss texts.
        struct Player
        {
            uint8_t color{};
            bool canBeHuman{};
            uint8_t alignmentMask{ 63 };
        };
        std::vector<Player> playerList;
        std::array<int8_t, 6> teamOfColor{ -1, -1, -1, -1, -1, -1 };
        std::string lossCondition;
        std::string victoryCondition;
    };

    ScenarioInfo readScenarioInfo( const std::filesystem::path & path )
    {
        ScenarioInfo result{ path.stem().string(), {} };
        std::ifstream input( path, std::ios::binary );
        if ( !input ) return result;
        const std::vector<uint8_t> data( std::istreambuf_iterator<char>( input ), {} );
        // H4CAMPAIGN, outer format version (u32), single/campaign flag (u8),
        // then the gzip stream. Do not scan arbitrary map bytes for strings.
        if ( data.size() < 18 || std::string( data.begin(), data.begin() + 10 ) != "H4CAMPAIGN"
             || data[14] != 0 || data[15] != 0x1f || data[16] != 0x8b )
            return result;
        const std::vector<uint8_t> plain = Compression::unzipGzip( std::vector<uint8_t>( data.begin() + 15, data.end() ) );
        size_t cursor = 0;
        bool good = true;
        const auto read8 = [&]() -> uint8_t {
            if ( cursor >= plain.size() ) { good = false; return 0; }
            return plain[cursor++];
        };
        const auto read16 = [&]() -> uint16_t {
            const uint16_t low = read8();
            return low | ( static_cast<uint16_t>( read8() ) << 8 );
        };
        const auto readText = [&]() -> std::string {
            const size_t length = read16();
            if ( !good || length > plain.size() - cursor ) { good = false; return {}; }
            const std::string text( plain.begin() + cursor, plain.begin() + cursor + length );
            cursor += length;
            return text;
        };
        const uint16_t format = read16();
        if ( format < 27 || format > 29 ) return result;
        result.version = format >= 28 ? static_cast<uint8_t>( read16() ) : 0;
        result.dimension = read16();
        const uint8_t levels = read8();
        for ( int i = 0; i < 4; ++i ) read8(); // map seed
        result.players = read8();
        if ( result.players < 1 || result.players > 6 || levels < 1 || levels > 2 || result.version > 2 ) return result;
        // Per-player block: color slot id (0-5), human-controllable flag, 2 unknown/reserved bytes,
        // then an allowed-race bitmask (default 0x3f = all 6 races, or a single bit to force one race).
        uint8_t humanMask = 0;
        for ( uint8_t player = 0; player < result.players; ++player ) {
            const uint8_t colorId = read8();
            const uint8_t isHuman = read8();
            read8();
            read8();
            const uint8_t alignmentMask = read8();
            if ( isHuman != 0 && colorId < 6 ) humanMask |= static_cast<uint8_t>( 1u << colorId );
            if ( colorId < 6 ) result.playerList.push_back( { colorId, isHuman != 0, alignmentMask } );
        }
        result.humanPlayers = static_cast<uint8_t>( std::bitset<8>( humanMask ).count() );
        result.title = readText();
        result.difficulty = read8();
        result.description = readText();
        const bool coreGood = good;
        // Team layout: 2 unknown/reserved bytes (always 0 in every sample file observed), then a
        // count of teams followed by one bitmask per team (bit N set = player color slot N belongs
        // to that team). "Number of Allies" is the number of teams that actually have more than one
        // member (i.e. how many alliance groups exist on the map) - verified against "Bandits of the
        // Rifen Maze" (a lone human vs. one 5-player AI alliance => 1 alliance group => allies == 1;
        // a same-size-largest-team-minus-one formula gives the wrong answer of 4 for that map).
        read8();
        read8();
        const uint8_t teamCount = read8();
        uint8_t alliedTeamCount = 0;
        for ( uint8_t team = 0; team < teamCount && good; ++team ) {
            const uint8_t teamMask = read8();
            if ( std::bitset<8>( teamMask ).count() > 1 ) ++alliedTeamCount;
            for ( uint8_t color = 0; color < 6; ++color ) {
                if ( ( teamMask & ( 1u << color ) ) != 0 && result.teamOfColor[color] < 0 )
                    result.teamOfColor[color] = static_cast<int8_t>( team );
            }
        }
        result.allies = good ? alliedTeamCount : 0;
        // Then the optional custom loss and victory condition texts (h4c_map_data.cpp parseMap).
        if ( good && read8() == 1 ) result.lossCondition = readText();
        if ( good && read8() == 1 ) result.victoryCondition = readText();
        if ( !good ) {
            result.lossCondition.clear();
            result.victoryCondition.clear();
        }
        if ( !coreGood || result.title.empty() || result.difficulty > 4 ) return result;
        switch ( result.dimension ) {
        case 76: result.mapSize = "S"; break;
        case 152: result.mapSize = "M"; break;
        case 228: result.mapSize = "L"; break;
        case 304: result.mapSize = "XL"; break;
        default: return result;
        }
        result.valid = true;
        return result;
    }

    // Word-wraps `text` to `width` for left-aligned drawing. Each '\n' starts a new line, so an
    // empty line between paragraphs stays a blank line.
    std::vector<std::string> wrapTextLines( const std::string & text, const int32_t width, const engine4heroes::FontSize size )
    {
        std::vector<std::string> lines;
        std::istringstream paragraphs( text );
        std::string paragraph;
        while ( std::getline( paragraphs, paragraph ) ) {
            std::istringstream words( paragraph );
            std::string word;
            std::string line;
            while ( words >> word ) {
                const std::string candidate = line.empty() ? word : line + " " + word;
                if ( !line.empty() && engine4heroes::Text{ candidate, { size, engine4heroes::FontColor::GRAY } }.width() > width ) {
                    lines.push_back( line );
                    line = word;
                }
                else
                    line = candidate;
            }
            lines.push_back( line );
        }
        return lines;
    }

    // The single-player new-game setup screen shown after a scenario is picked: resource
    // "dialog.new_game_options", built by heroes4.exe FUN_007C1E20 (UI.md 2a). One row per player
    // of the map in colour order - colour, alignment, name with the human checkbox, team - and on
    // the right the victory/loss text, the map description, the guards toggle and the difficulty.
    // Returns the choices on Begin and nothing on Back.
    std::optional<Game::GameSetup> showScenarioSetupDialog( const ScenarioInfo & info, const bool preview = false )
    {
        using engine4heroes::FontColor;
        using engine4heroes::FontSize;
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        engine4heroes::Image snapshot;
        engine4heroes::Copy( display, snapshot );

        const auto & background = Assets::getImage( ImageId::LAYERS_NEW_GAME_OPTIONS, 3 );
        const int32_t x = ( display.width() - background.width() ) / 2;
        const int32_t y = ( display.height() - background.height() ) / 2;
        // Every other image of the resource is a marker giving where a control goes.
        const auto marker = [x, y]( const uint32_t index, const int32_t row = 0 ) {
            const auto & sprite = Assets::getImage( ImageId::LAYERS_NEW_GAME_OPTIONS, index );
            return engine4heroes::Rect{ x + sprite.x(), y + sprite.y() + row * 74, sprite.width(), sprite.height() }; // Player_1..6 are 74 apart
        };
        enum : uint32_t
        {
            ALIGNMENT_ARROWS = 0,
            ALIGNMENT_TITLE = 1,
            BACK_BUTTON = 2,
            BEGIN_BUTTON = 4,
            COLOR_ARROWS = 5,
            COLOR_TITLE = 6,
            GUARD_HIGHLIGHTED = 7,
            GUARD_HIGHLIGHTED_PRESSED = 8,
            GUARD_PRESSED = 9,
            GUARD_RELEASED = 10,
            GUARD_TEXT = 11,
            DIFFICULTY_TEXT = 12,
            HUMAN_CHECKBOX = 13,
            LEFT_DISABLED = 14,
            MAP_DESCRIPTION = 18,
            NAME_TITLE = 19,
            PLAYER_BACKGROUND = 26,
            PLAYER_DIFFICULTY = 27,
            PLAYER_DIFFICULTY_BOX = 28,
            PLAYER_FLAG = 29,
            PLAYER_NAME = 30,
            RIGHT_DISABLED = 31,
            TEAM_FLAG = 35,
            TEAM_TITLE = 36,
            VICTORY_LOSS_CONDITION = 39
        };

        std::array<bool, 6> present{};
        std::array<bool, 6> canBeHuman{};
        std::array<uint8_t, 6> alignmentMask{ 63, 63, 63, 63, 63, 63 };
        for ( const auto & player : info.playerList ) {
            present[player.color] = true;
            canBeHuman[player.color] = player.canBeHuman;
            alignmentMask[player.color] = ( player.alignmentMask & 63 ) != 0 ? ( player.alignmentMask & 63 ) : 63;
        }
        const auto singleAlignment = [&alignmentMask]( const uint8_t color ) -> int8_t {
            const uint8_t mask = alignmentMask[color];
            if ( std::bitset<8>( mask ).count() != 1 )
                return -1;
            for ( int8_t bit = 0; bit < 6; ++bit ) {
                if ( ( mask & ( 1u << bit ) ) != 0 )
                    return bit;
            }
            return -1;
        };

        // Rows start in colour order. The first colour a human may play is the human "Player";
        // every other row is "Computer" (FUN_007C0E60). Alignment starts on Random unless the map
        // allows exactly one, which then is fixed. Teams start as the map's, numbered in the order
        // they first appear down the rows. A team belongs to a colour, so it moves with the colour
        // when rows swap colours; unlike the original it can be changed (deliberate, UI.md 2a).
        std::vector<Game::PlayerSetup> rows;
        std::map<int32_t, int32_t> shownTeam;
        std::array<int32_t, 6> teamOfColor{};
        for ( uint8_t color = 0; color < 6; ++color ) {
            if ( !present[color] )
                continue;
            Game::PlayerSetup row;
            row.color = color;
            row.alignment = singleAlignment( color );
            const bool firstHuman = canBeHuman[color] && std::none_of( rows.begin(), rows.end(), []( const Game::PlayerSetup & r ) { return r.human; } );
            row.human = firstHuman;
            row.name = firstHuman ? "Player" : "Computer";
            // A colour no team mask names is a team of its own.
            const int32_t mapTeam = info.teamOfColor[color] >= 0 ? info.teamOfColor[color] : 100 + color;
            const auto team = shownTeam.emplace( mapTeam, static_cast<int32_t>( shownTeam.size() ) ).first;
            teamOfColor[color] = team->second;
            row.team = team->second;
            rows.push_back( row );
        }

        int32_t difficulty = 1; // "Intermediate Game"
        bool mobileGuards = false; // "Stationary Guards"
        int32_t editingRow = -1;
        size_t nameCursor = 0;
        constexpr int32_t nameMaxWidth = 200;

        // heroes4.exe's H4Player / H4Alignment order to layers.icons.flags.38 frames.
        constexpr std::array<uint32_t, 6> colorBannerFrame{ 11, 0, 3, 7, 9, 12 }; // red blue green orange purple teal
        // Indexed by alignmentMask bit, heroes4.exe's order: life order death chaos nature might.
        constexpr std::array<uint32_t, 6> alignmentIconFrame{ 4, 8, 2, 1, 6, 5 };
        constexpr uint32_t randomAlignmentFrame = 10;
        constexpr uint32_t firstTeamFrame = 13;
        constexpr std::array<const char *, 5> difficultyNames{ "Novice Game", "Intermediate Game", "Advanced Game", "Expert Game", "Champion Game" };
        constexpr std::array<uint32_t, 5> difficultyIconFrame{ 0, 4, 2, 1, 3 }; // layers.icons.difficulty_60: easy expert hard impossible normal

        // layers.button.arrows: a set per colour (for the colour arrows) plus the gold "Alignment"
        // set, each down disabled/highlighted/pressed/released then up disabled/highlighted/
        // pressed/released - except Orange's, which has no down-disabled frame. The disabled frames
        // are the same grey in every set, so the Alignment set's serve them all.
        enum class ArrowState : int32_t
        {
            Disabled,
            Highlighted,
            Pressed,
            Released
        };
        const auto arrowFrame = []( const int32_t colorSet, const bool up, const ArrowState state ) -> uint32_t {
            if ( state == ArrowState::Disabled )
                return up ? 4 : 0;
            constexpr std::array<int32_t, 6> firstFrame{ 39, 8, 16, 23, 31, 47 }; // red blue green orange purple teal
            const int32_t first = colorSet < 0 ? 0 : firstFrame[colorSet];
            return static_cast<uint32_t>( first + ( up ? 4 : 0 ) + static_cast<int32_t>( state ) );
        };
        const auto upArea = [&marker]( const uint32_t column, const int32_t row ) {
            const auto m = marker( column, row );
            return engine4heroes::Rect{ m.x + 4, m.y + 4, 35, 30 };
        };
        const auto downArea = [&marker]( const uint32_t column, const int32_t row ) {
            const auto m = marker( column, row );
            return engine4heroes::Rect{ m.x + 4, m.y + 34, 35, 32 };
        };
        const auto nameArea = [&marker]( const int32_t row ) { return marker( PLAYER_NAME, row ); };
        const auto checkboxArea = [&marker]( const int32_t row ) {
            const auto m = marker( HUMAN_CHECKBOX, row );
            return engine4heroes::Rect{ m.x, m.y, 34, 29 };
        };

        const int32_t humanCapableCount = static_cast<int32_t>( std::count( canBeHuman.begin(), canBeHuman.end(), true ) );
        // Colour arrows only for a human row, and only when the map has another colour a human may
        // take (FUN_007C0E60, map +0x38); alignment arrows unless the map fixes the alignment.
        const auto colorArrowsEnabled = [&]( const Game::PlayerSetup & row ) { return row.human && humanCapableCount >= 2; };
        const auto alignmentArrowsEnabled = [&]( const Game::PlayerSetup & row ) { return singleAlignment( row.color ) < 0; };
        const auto anyHuman = [&rows]() { return std::any_of( rows.begin(), rows.end(), []( const Game::PlayerSetup & r ) { return r.human; } ); };

        const auto arrowState = [&events]( const bool enabled, const engine4heroes::Rect & area ) {
            if ( !enabled )
                return ArrowState::Disabled;
            if ( events.isMouseLeftButtonPressedAndHeldInArea( area ) )
                return ArrowState::Pressed;
            return events.isMouseCursorPosInArea( area ) ? ArrowState::Highlighted : ArrowState::Released;
        };
        const auto drawArrows = [&]( const uint32_t column, const int32_t row, const int32_t colorSet, const bool enabled ) {
            const auto m = marker( column, row );
            for ( const bool up : { true, false } ) {
                const auto state = arrowState( enabled, up ? upArea( column, row ) : downArea( column, row ) );
                const auto & sprite = Assets::getImage( ImageId::LAYERS_BUTTON_ARROWS, arrowFrame( colorSet, up, state ) );
                engine4heroes::Blit( sprite, display, m.x + sprite.x(), m.y + sprite.y() );
            }
        };
        const auto drawIcon = [&display]( const int32_t resource, const uint32_t frame, const engine4heroes::Rect & at ) {
            const auto & sprite = Assets::getImage( resource, frame );
            engine4heroes::Blit( sprite, display, at.x + sprite.x(), at.y + sprite.y() );
        };
        const auto drawCentered = [&display]( const std::string & value, const engine4heroes::Rect & area, const FontSize size ) {
            const engine4heroes::Text text{ value, { size, FontColor::GRAY } };
            text.draw( area.x, area.y + ( area.height - text.height( area.width ) ) / 2, area.width, display );
        };
        const auto drawParagraphs = [&display]( const std::string & value, const engine4heroes::Rect & area ) {
            int32_t lineY = area.y + 4;
            for ( const std::string & line : wrapTextLines( value, area.width - 12, FontSize::SMALL ) ) {
                const engine4heroes::Text text{ line, { FontSize::SMALL, FontColor::GRAY } };
                const int32_t height = std::max( text.height(), 18 );
                if ( lineY + height > area.y + area.height )
                    break;
                text.draw( area.x + 6, lineY, display );
                lineY += height;
            }
        };
        const auto drawLargeButton = [&]( const uint32_t index, const char * label, const bool enabled ) {
            const auto area = marker( index );
            const bool pressed = enabled && events.isMouseLeftButtonPressedAndHeldInArea( area );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_LARGE_BUTTON, enabled ? ( pressed ? 2 : 4 ) : 0 ), display, area.x, area.y );
            const engine4heroes::Text text{ label, { FontSize::SMALL, FontColor::GRAY } };
            text.draw( area.x + ( pressed ? 2 : 0 ), area.y + 11 + ( pressed ? 2 : 0 ), area.width, display );
        };

        const auto redraw = [&]() {
            engine4heroes::Copy( snapshot, display );
            engine4heroes::Blit( background, display, x, y );

            drawCentered( "Color", marker( COLOR_TITLE ), FontSize::SMALL );
            drawCentered( "Alignment", marker( ALIGNMENT_TITLE ), FontSize::SMALL );
            drawCentered( "Name", marker( NAME_TITLE ), FontSize::SMALL );
            drawCentered( "Team", marker( TEAM_TITLE ), FontSize::SMALL );

            for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r ) {
                const Game::PlayerSetup & row = rows[r];
                drawIcon( ImageId::LAYERS_NEW_GAME_OPTIONS, PLAYER_BACKGROUND, { x, y + r * 74, 0, 0 } );
                drawArrows( COLOR_ARROWS, r, row.color, colorArrowsEnabled( row ) );
                drawIcon( ImageId::LAYERS_ICONS_FLAGS_38, colorBannerFrame[row.color], marker( PLAYER_FLAG, r ) );
                drawIcon( ImageId::LAYERS_ICONS_FLAGS_38, row.alignment >= 0 ? alignmentIconFrame[row.alignment] : randomAlignmentFrame, marker( PLAYER_FLAG, r ) );
                drawArrows( ALIGNMENT_ARROWS, r, -1, alignmentArrowsEnabled( row ) );

                const auto name = nameArea( r );
                std::string shownName = row.name;
                if ( editingRow == r && !preview )
                    shownName.insert( std::min( nameCursor, shownName.size() ), "|" );
                const engine4heroes::Text nameText{ shownName, { FontSize::TITLE, FontColor::GRAY } };
                nameText.draw( name.x, name.y + ( name.height - nameText.height() ) / 2 + 2, display );

                if ( canBeHuman[row.color] ) {
                    const auto box = checkboxArea( r );
                    drawCheckbox( row.human, events.isMouseCursorPosInArea( box ), box.x, box.y, display );
                }
                // The team number sits on a banner of the row's colour, like the alignment icon.
                drawIcon( ImageId::LAYERS_ICONS_FLAGS_38, colorBannerFrame[row.color], marker( TEAM_FLAG, r ) );
                drawIcon( ImageId::LAYERS_ICONS_FLAGS_38, firstTeamFrame + static_cast<uint32_t>( std::clamp( row.team, 0, 5 ) ), marker( TEAM_FLAG, r ) );
            }

            const std::string loss = info.lossCondition.empty() ? "Lose all towns and armies." : info.lossCondition;
            const std::string victory = info.victoryCondition.empty() ? "Be the only player to own towns." : info.victoryCondition;
            drawParagraphs( "Loss Condition: " + loss + "\n\nVictory Condition: " + victory, marker( VICTORY_LOSS_CONDITION ) );
            drawParagraphs( info.description, marker( MAP_DESCRIPTION ) );

            // The guards toggle is a two-state button: pressed = Mobile Guards (FUN_007C15C0).
            const auto guardArea = marker( GUARD_RELEASED );
            const bool guardHover = events.isMouseCursorPosInArea( guardArea );
            const bool guardDown = mobileGuards != events.isMouseLeftButtonPressedAndHeldInArea( guardArea );
            drawIcon( ImageId::LAYERS_NEW_GAME_OPTIONS, guardDown ? ( guardHover ? GUARD_HIGHLIGHTED_PRESSED : GUARD_PRESSED ) : ( guardHover ? GUARD_HIGHLIGHTED : GUARD_RELEASED ),
                      { x, y, 0, 0 } );
            drawCentered( mobileGuards ? "Mobile Guards" : "Stationary Guards", marker( GUARD_TEXT ), FontSize::SMALL );

            drawIcon( ImageId::LAYERS_NEW_GAME_OPTIONS, PLAYER_DIFFICULTY_BOX, { x, y, 0, 0 } );
            drawIcon( ImageId::LAYERS_ICONS_DIFFICULTY_60, difficultyIconFrame[difficulty], marker( PLAYER_DIFFICULTY ) );
            // Left/Right images: Disabled, Highlighted, Pressed, Released.
            for ( const uint32_t first : { static_cast<uint32_t>( LEFT_DISABLED ), static_cast<uint32_t>( RIGHT_DISABLED ) } ) {
                const bool enabled = first == LEFT_DISABLED ? difficulty > 0 : difficulty < 4;
                const auto state = arrowState( enabled, marker( first ) );
                drawIcon( ImageId::LAYERS_NEW_GAME_OPTIONS, first + static_cast<uint32_t>( state ), { x, y, 0, 0 } );
            }
            drawCentered( difficultyNames[difficulty], marker( DIFFICULTY_TEXT ), FontSize::SMALL );

            drawLargeButton( BACK_BUTTON, "Back", true );
            drawLargeButton( BEGIN_BUTTON, "Begin", anyHuman() );
            display.render();
        };

        const auto stopEditing = [&]() {
            if ( editingRow >= 0 && rows[editingRow].name.empty() )
                rows[editingRow].name = "Player";
            editingRow = -1;
        };

        redraw();
        if ( preview ) {
            engine4heroes::save( display, "setup-preview.png" );
            engine4heroes::Copy( snapshot, display );
            return {};
        }
        while ( events.HandleEvents( true, true ) ) {
            bool clicked = false;
            for ( int32_t r = 0; r < static_cast<int32_t>( rows.size() ); ++r ) {
                Game::PlayerSetup & row = rows[r];
                for ( const int32_t step : { -1, 1 } ) {
                    // Colour: the next colour (mod 6) a human may play. This row takes over that
                    // colour's map slot and swaps colour, alignment and team with the row that had it;
                    // names and human flags stay put (FUN_007C0A60).
                    const auto colorArea = step < 0 ? upArea( COLOR_ARROWS, r ) : downArea( COLOR_ARROWS, r );
                    if ( colorArrowsEnabled( row ) && events.MouseClickLeft( colorArea ) ) {
                        int32_t color = row.color;
                        for ( int32_t tries = 0; tries < 6; ++tries ) {
                            color = ( color + step + 6 ) % 6;
                            if ( canBeHuman[color] )
                                break;
                        }
                        const auto other = std::find_if( rows.begin(), rows.end(), [color]( const Game::PlayerSetup & p ) { return p.color == color; } );
                        if ( other != rows.end() && &*other != &row ) {
                            std::swap( other->color, row.color );
                            std::swap( other->alignment, row.alignment );
                            other->team = teamOfColor[other->color];
                            row.team = teamOfColor[row.color];
                        }
                        clicked = true;
                    }
                    // Alignment: Random, then each alignment the map allows, round (FUN_007C09D0).
                    const auto alignmentArea = step < 0 ? upArea( ALIGNMENT_ARROWS, r ) : downArea( ALIGNMENT_ARROWS, r );
                    if ( alignmentArrowsEnabled( row ) && events.MouseClickLeft( alignmentArea ) ) {
                        const int32_t current = row.alignment;
                        int32_t next = current;
                        for ( ;; ) {
                            next += step;
                            if ( next > 5 ) {
                                next = -1;
                                break;
                            }
                            if ( next < -1 )
                                next = 5;
                            else if ( next == -1 )
                                break;
                            if ( next == current || ( alignmentMask[row.color] & ( 1u << next ) ) != 0 )
                                break;
                        }
                        row.alignment = static_cast<int8_t>( next );
                        clicked = true;
                    }
                }
                // Team (deliberate, not in the original): left click the flag for the next team, right
                // click for the previous, over as many teams as there are players (team_1..team_6).
                // The team is the colour's, so it follows the colour through swaps.
                const auto teamArea = marker( TEAM_FLAG, r );
                const int32_t teamCount = static_cast<int32_t>( std::min<size_t>( rows.size(), 6 ) );
                if ( events.MouseClickLeft( teamArea ) ) {
                    row.team = teamOfColor[row.color] = ( row.team + 1 ) % teamCount;
                    clicked = true;
                }
                else if ( events.MouseClickRight( teamArea ) ) {
                    row.team = teamOfColor[row.color] = ( row.team + teamCount - 1 ) % teamCount;
                    clicked = true;
                }
                if ( canBeHuman[row.color] && events.MouseClickLeft( checkboxArea( r ) ) ) {
                    stopEditing();
                    row.human = !row.human;
                    if ( row.human ) {
                        const auto humans = std::count_if( rows.begin(), rows.end(), []( const Game::PlayerSetup & p ) { return p.human; } );
                        row.name = humans == 1 ? "Player" : "Player " + std::to_string( humans );
                    }
                    else
                        row.name = "Computer";
                    clicked = true;
                }
                if ( row.human && events.MouseClickLeft( nameArea( r ) ) ) {
                    if ( editingRow != r ) {
                        stopEditing();
                        editingRow = r;
                    }
                    nameCursor = row.name.size();
                }
            }

            if ( editingRow >= 0 ) {
                std::string & name = rows[editingRow].name;
                if ( events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                    stopEditing();
                    redraw();
                    continue;
                }
                if ( events.isAnyKeyPressed() && !events.isKeyPressed( engine4heroes::Key::KEY_UP ) && !events.isKeyPressed( engine4heroes::Key::KEY_DOWN ) ) {
                    const std::string previousName = name;
                    const size_t previousCursor = nameCursor;
                    // Text::width() asserts on empty text, and deleting the last letter leaves none.
                    nameCursor = engine4heroes::InsertKeySym( name, nameCursor, events.getPressedKeyValue(), LocalEvent::getCurrentKeyModifiers() );
                    if ( name.size() > 32 || ( !name.empty() && engine4heroes::Text{ name, { FontSize::TITLE, FontColor::GRAY } }.width() > nameMaxWidth ) ) {
                        name = previousName;
                        nameCursor = previousCursor;
                    }
                }
            }

            const auto guardArea = marker( GUARD_RELEASED );
            if ( events.MouseClickLeft( guardArea ) ) {
                mobileGuards = !mobileGuards;
                clicked = true;
            }
            if ( difficulty > 0 && events.MouseClickLeft( marker( LEFT_DISABLED ) ) ) {
                --difficulty;
                clicked = true;
            }
            if ( difficulty < 4 && events.MouseClickLeft( marker( RIGHT_DISABLED ) ) ) {
                ++difficulty;
                clicked = true;
            }
            if ( clicked )
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );

            if ( events.MouseClickLeft( marker( BACK_BUTTON ) ) || ( editingRow < 0 && events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                engine4heroes::Copy( snapshot, display );
                display.render();
                return {};
            }
            if ( anyHuman() && ( events.MouseClickLeft( marker( BEGIN_BUTTON ) ) || ( editingRow < 0 && events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                stopEditing();
                Game::GameSetup setup;
                setup.players = rows;
                setup.difficulty = difficulty;
                setup.mobileGuards = mobileGuards;
                engine4heroes::Copy( snapshot, display );
                return setup;
            }
            redraw();
        }
        return {};
    }

    bool showScenarioDialog( const bool preview = false )
    {
        namespace fs = std::filesystem;
        struct ScenarioEntry {
            std::filesystem::path path;
            ScenarioInfo info;
            bool isFolder = false;
        };

        fs::path currentMapDirectory = fs::path( GameSave::loadDirectory() ).parent_path() / "maps";

        auto loadScenarios = [&]() -> std::vector<ScenarioEntry> {
            std::vector<ScenarioEntry> scenarios;
            std::error_code error;

            // Add parent folder entry if not at root
            if ( currentMapDirectory != currentMapDirectory.parent_path() ) {
                ScenarioInfo parentInfo;
                parentInfo.title = "[Parent Folder]";
                parentInfo.valid = true;
                scenarios.push_back( { currentMapDirectory.parent_path(), parentInfo, true } );
            }

            // Add subfolders
            for ( const auto & entry : fs::directory_iterator( currentMapDirectory, error ) ) {
                if ( !error && entry.is_directory() ) {
                    ScenarioInfo folderInfo;
                    folderInfo.title = "[" + entry.path().filename().string() + "]";
                    folderInfo.valid = true;
                    scenarios.push_back( { entry.path(), folderInfo, true } );
                }
            }

            // Add scenario files
            for ( const auto & entry : fs::directory_iterator( currentMapDirectory, error ) ) {
                if ( !error && entry.is_regular_file() && entry.path().extension() == ".h4c" ) {
                    const auto info = readScenarioInfo( entry.path() );
                    if ( info.valid ) scenarios.push_back( { entry.path(), info, false } );
                }
            }

            std::sort( scenarios.begin(), scenarios.end(), []( const ScenarioEntry & left, const ScenarioEntry & right ) {
                if ( left.isFolder != right.isFolder ) return left.isFolder;
                return left.info.title < right.info.title;
            } );
            return scenarios;
        };

        std::vector<ScenarioEntry> scenarios = loadScenarios();

        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        engine4heroes::Image snapshot;
        engine4heroes::Copy( display, snapshot );
        const auto & background = Assets::getImage( ImageId::LAYERS_NEW_GAME, 4 );
        int32_t x = ( display.width() - background.width() ) / 2;
        int32_t y = ( display.height() - background.height() ) / 2;
        int32_t selected = scenarios.empty() ? -1 : 0;
        int32_t first = 0;
        int32_t descriptionScroll = 0;
        Game::ScrollInput descriptionScrollInput; // the description box's arrows
        Game::ScrollInput listScroll; // the scenario list's scroll bar
        constexpr int32_t rowCount = 10;
        int32_t maxFirst{};
        bool dragging = false;
        engine4heroes::Point dragOffset;
        // Column order: Map Size, Difficulty, Players, Human Players, Number of Allies, Map Type.
        // Each header icon set follows the same normal/hover/pressed = N/N-1/N+1 pattern already
        // verified for the first four columns, and the Human Players / Allies frames (15 / 2) match
        // the icons already confirmed for their "Show:" dialog rows.
        constexpr std::array<uint32_t, 6> headerNormal{ 37, 12, 33, 15, 2, 30 };
        constexpr std::array<uint32_t, 6> headerHover{ 36, 11, 32, 14, 1, 29 };
        constexpr std::array<uint32_t, 6> headerPressed{ 38, 13, 34, 16, 3, 31 };
        // Reference behavior: hidden columns aren't left as stretched empty boxes - the Title column
        // absorbs their freed space, and the remaining visible metadata columns keep their original
        // fixed width but pack against the table's right edge. That edge is a fixed point in the
        // dialog artwork (744 = 480 + 4*66, where the original four columns land when all visible) -
        // it must NOT scale with the total possible column count, or visible columns get pushed past
        // the actual table border into the main menu behind the dialog.
        constexpr int32_t columnSlotWidth = 66;
        constexpr int32_t columnAreaRight = 480 + 4 * columnSlotWidth;
        std::array<bool, 6> columnVisible{ true, true, true, true, true, true };
        std::array<int32_t, 6> columnSlotX{ 480, 546, 612, 678, 744, 810 }; // left edge of each column's slot, if visible
        int32_t titleBoundaryX = 480; // right edge of the title's flexible area
        const auto recomputeColumnLayout = [&]() {
            columnVisible = { scenarioColumnVisibility.mapSize,     scenarioColumnVisibility.difficulty,
                              scenarioColumnVisibility.players,     scenarioColumnVisibility.humanPlayers,
                              scenarioColumnVisibility.allies,      scenarioColumnVisibility.mapType };
            int32_t currentRight = columnAreaRight;
            for ( int i = 5; i >= 0; --i ) {
                if ( columnVisible[i] ) {
                    columnSlotX[i] = currentRight - columnSlotWidth;
                    currentRight -= columnSlotWidth;
                }
            }
            titleBoundaryX = currentRight;
        };
        // headerCenterX[i] == columnX[i] + 37 for all four columns (verified); reuse that fixed
        // offset against the now-dynamic columnSlotX instead of a separate fixed array.
        constexpr int32_t columnCenterOffset = 37;
        constexpr int32_t headerCenterY{ 54 };
        int sortColumn = -1;
        bool ascending = true;
        std::vector<int32_t> filteredScenarios;
        const auto rebuildFilter = [&]() {
            filteredScenarios.clear();
            for ( size_t i = 0; i < scenarios.size(); ++i ) filteredScenarios.push_back( static_cast<int32_t>( i ) );
            std::stable_sort( filteredScenarios.begin(), filteredScenarios.end(), [&]( const int left, const int right ) {
                const auto & l = scenarios[left].info;
                const auto & r = scenarios[right].info;
                int lv = 0, rv = 0;
                switch ( sortColumn ) {
                case 0: lv = l.dimension; rv = r.dimension; break;
                case 1: lv = l.difficulty; rv = r.difficulty; break;
                case 2: lv = l.players; rv = r.players; break;
                case 3: lv = l.humanPlayers; rv = r.humanPlayers; break;
                case 4: lv = l.allies; rv = r.allies; break;
                case 5: lv = l.version; rv = r.version; break;
                default: return ascending ? l.title < r.title : l.title > r.title;
                }
                if ( lv == rv ) return l.title < r.title;
                return ascending ? lv < rv : lv > rv;
            } );
            maxFirst = std::max( 0, static_cast<int32_t>( filteredScenarios.size() ) - rowCount );
            first = std::clamp( first, 0, maxFirst );
        };
        rebuildFilter();
        const auto rowPosition = [&]( const int32_t row ) { return engine4heroes::Point{ x + 30, y + 85 + row * 34 }; };
        const auto headerArea = [&]( const size_t icon ) {
            return engine4heroes::Rect{ x + columnSlotX[icon] + columnCenterOffset - 29, y + 30, 58, 49 };
        };
        const auto drawCellText = [&]( const std::string & value, const engine4heroes::Rect & area, const bool selectedRow, const bool centered,
                                       const engine4heroes::FontSize fontSize = engine4heroes::FontSize::NORMAL, const int32_t offsetX = 0,
                                       const int32_t offsetY = 0 ) {
            const auto color = selectedRow ? engine4heroes::FontColor::WHITE : engine4heroes::FontColor::GRAY;
            engine4heroes::Text text{ value, { fontSize, color } };
            text.fitToOneRow( area.width - 8 );
            const int32_t textX = ( centered ? area.x + ( area.width - text.width() ) / 2 : area.x + 4 ) + offsetX;
            const int32_t textY = area.y + ( area.height - text.height() ) / 2 + offsetY;
            text.draw( textX, textY, display );
        };
        const auto drawAtMarker = [&]( const uint32_t index ) {
            const auto & marker = Assets::getImage( ImageId::LAYERS_NEW_GAME, index );
            return engine4heroes::Point{ x + marker.x(), y + marker.y() };
        };
        const auto redraw = [&]() {
            recomputeColumnLayout();
            engine4heroes::Copy( snapshot, display );
            engine4heroes::Blit( background, display, x, y );
            const auto listPosition = drawAtMarker( 6 );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_NEW_GAME, 6 ), display, listPosition.x, listPosition.y );
            const engine4heroes::Point titlePosition{ x + 34, y + 43 };
            const engine4heroes::Text title{ "Scenario Name", { engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY } };
            title.draw( titlePosition.x, titlePosition.y, display );

            for ( int32_t row = 0; row < rowCount && first + row < static_cast<int32_t>( filteredScenarios.size() ); ++row ) {
                const int32_t scenarioIndex = filteredScenarios[first + row];
                const auto marker = rowPosition( row );
                if ( selected == scenarioIndex ) {
                    // Pixel-measured against the row's own border: it ends at marker.x-3 (left) and
                    // marker.y-1 (top), and the cell's right border sits at marker.x+713. The old
                    // marker.x/marker.y+1 origin left a 1-3px gap on three sides while the bottom
                    // (which already matched the border) stayed flush.
                    engine4heroes::Image highlight;
                    highlight.resize( 716, 26 );
                    // R and B swapped from the original 0xFF555AA7 - that value was tuned to
                    // *display* as blue/purple back when the live-rendering pipeline had a real
                    // R/B channel-swap bug (now fixed - see project history), so it displayed
                    // correctly by accident. With the actual bug fixed, the same raw value now
                    // renders as its true color (a reddish-brown) instead - swapping R and B here
                    // restores the intended blue/purple highlight.
                    highlight.fill( 0xFFA75A55 );
                    engine4heroes::Blit( highlight, display, marker.x - 3, marker.y - 1 );
                }
                // Hidden metadata columns free up space for the title, same as the original browser.
                // Floor is lower than the original 450: with up to 6 columns visible at once (Human
                // Players / Number of Allies included) the metadata area alone can exceed the space
                // the fixed-width dialog art has for 4, so the title must be able to shrink further.
                const int32_t titleWidth = std::max( 150, x + titleBoundaryX - marker.x );
                drawCellText( scenarios[scenarioIndex].info.title, { marker.x, marker.y, titleWidth, 26 }, selected == scenarioIndex, false, engine4heroes::FontSize::LARGE, -2, 2 );
            }

            // The original browser splits each scenario row into map size, difficulty, player count
            // and game-version columns. Frame 39 is the original repeating gold column separator.
            // columnSlotX[i]/columnVisible[i] (recomputed above) pack visible columns against the
            // table's right edge, so hidden ones don't leave a stretched or empty box behind.
            const auto & columnSeparator = Assets::getImage( ImageId::LAYERS_NEW_GAME, 39 );
            for ( size_t i = 0; i < columnSlotX.size(); ++i ) {
                if ( columnVisible[i] )
                    engine4heroes::Blit( columnSeparator, display, x + columnSlotX[i], y + 30 );
            }
            for ( size_t icon = 0; icon < headerNormal.size(); ++icon ) {
                if ( !columnVisible[icon] )
                    continue;
                const auto area = headerArea( icon );
                const bool pressed = events.isMouseLeftButtonPressedAndHeldInArea( area );
                const bool hovered = area & events.getMouseCursorPos();
                const uint32_t sprite = pressed ? headerPressed[icon] : ( hovered ? headerHover[icon] : headerNormal[icon] );
                const auto & image = Assets::getImage( ImageId::LAYERS_NEW_GAME, sprite );
                const int32_t centerX = x + columnSlotX[icon] + columnCenterOffset;
                engine4heroes::Blit( image, display, centerX - image.width() / 2, y + headerCenterY - image.height() / 2 );
            }
            for ( int32_t row = 0; row < rowCount && first + row < static_cast<int32_t>( filteredScenarios.size() ); ++row ) {
                const int32_t scenarioIndex = filteredScenarios[first + row];
                const auto marker = rowPosition( row );
                const auto & scenario = scenarios[scenarioIndex];
                const auto & info = scenario.info;

                if ( !scenario.isFolder ) {
                    if ( columnVisible[0] )
                        drawCellText( info.mapSize, { x + columnSlotX[0] + 9, marker.y, 57, 26 }, selected == scenarioIndex, true );

                    // Difficulty icon column - centered in the column.
                    constexpr std::array<uint32_t, 5> difficultyFrames{ 0, 4, 2, 1, 3 }; // Easy, Normal, Hard, Expert, Impossible
                    if ( columnVisible[1] && info.difficulty < difficultyFrames.size() ) {
                        const auto & diffIcon = Assets::getImage( ImageId::SCENARIO_DIFFICULTY, difficultyFrames[info.difficulty] );
                        if ( !diffIcon.empty() ) {
                            const int32_t centerX = x + columnSlotX[1] + columnCenterOffset;
                            engine4heroes::Blit( diffIcon, display, centerX - diffIcon.width() / 2, marker.y + ( 26 - diffIcon.height() ) / 2 );
                        }
                    }

                    // Players count column
                    if ( columnVisible[2] )
                        drawCellText( std::to_string( info.players ), { x + columnSlotX[2] + 9, marker.y, 57, 26 }, selected == scenarioIndex, true );

                    // Human players count column
                    if ( columnVisible[3] )
                        drawCellText( std::to_string( info.humanPlayers ), { x + columnSlotX[3] + 9, marker.y, 57, 26 }, selected == scenarioIndex, true );

                    // Number of allies column
                    if ( columnVisible[4] )
                        drawCellText( std::to_string( info.allies ), { x + columnSlotX[4] + 9, marker.y, 57, 26 }, selected == scenarioIndex, true );

                    // Version icon column - centered in the column
                    constexpr std::array<uint32_t, 3> versionFrames{ 4, 0, 1 }; // Heroes IV, Gathering Storm, Winds of War
                    if ( columnVisible[5] && info.version < versionFrames.size() ) {
                        const auto & verIcon = Assets::getImage( ImageId::SCENARIO_VERSION, versionFrames[info.version] );
                        if ( !verIcon.empty() ) {
                            const int32_t centerX = x + columnSlotX[5] + columnCenterOffset;
                            engine4heroes::Blit( verIcon, display, centerX - verIcon.width() / 2, marker.y + ( 26 - verIcon.height() ) / 2 );
                        }
                    }
                }
            }

            // Frame 9 is already a complete, self-contained bordered box (gold frame + parchment fill).
            // Frame 8 is a separate near-blank sprite with a stray divider line baked into its top edge;
            // blitting it here produced the unwanted horizontal line. Keep descriptionInner only as the
            // text-positioning anchor, without drawing its sprite.
            const auto descriptionOuter = drawAtMarker( 9 );
            const auto descriptionInner = drawAtMarker( 8 );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_NEW_GAME, 9 ), display, descriptionOuter.x, descriptionOuter.y );
            if ( selected >= 0 ) {
                const engine4heroes::Text descriptionTitle{ "Map Description:", { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                descriptionTitle.draw( descriptionInner.x + 5, descriptionInner.y + 7, display );
            }
            const std::string description = selected >= 0 ? scenarios[selected].info.description : "No scenarios were found in the maps folder.";

            // Wrap the whole description into lines first (narrower than the box to leave room for
            // the scrollbar), then only render the lines currently scrolled into view.
            constexpr int32_t descWrapWidth = 460;
            constexpr int32_t descLineHeight = 16;
            constexpr int32_t descVisibleLines = 5;
            std::vector<std::string> descLines;
            {
                std::istringstream words( description );
                std::string word, line;
                while ( words >> word ) {
                    engine4heroes::Text candidate{ line.empty() ? word : line + " " + word, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                    if ( !line.empty() && candidate.width() > descWrapWidth ) {
                        descLines.push_back( line );
                        line.clear();
                    }
                    if ( !line.empty() ) line += " ";
                    line += word;
                }
                if ( !line.empty() ) descLines.push_back( line );
            }
            const int32_t descMaxScroll = std::max( 0, static_cast<int32_t>( descLines.size() ) - descVisibleLines );
            descriptionScroll = std::clamp( descriptionScroll, 0, descMaxScroll );
            for ( int32_t i = 0; i < descVisibleLines && descriptionScroll + i < static_cast<int32_t>( descLines.size() ); ++i ) {
                engine4heroes::Text{ descLines[descriptionScroll + i], { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } }.draw(
                    descriptionInner.x + 5, descriptionInner.y + 24 + i * descLineHeight, display );
            }

            // Description box scroll buttons: just the up/down caps, no draggable thumb.
            if ( descMaxScroll > 0 ) {
                constexpr int32_t descScrollTopHeight = 50;
                const int32_t descScrollRailX = descriptionInner.x + 480;
                const int32_t descScrollRailY = descriptionInner.y + 5;

                const bool descTopPressed = descriptionScroll > 0 && events.isMouseLeftButtonPressedAndHeldInArea( { descScrollRailX, descScrollRailY, 39, descScrollTopHeight } );
                const bool descBottomPressed = descriptionScroll < descMaxScroll
                    && events.isMouseLeftButtonPressedAndHeldInArea( { descScrollRailX, descScrollRailY + descScrollTopHeight, 39, 56 } );
                const auto & descScrollTop = Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, descTopPressed ? 4 : 5 );
                const auto & descScrollBottom = Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, descBottomPressed ? 1 : 2 );

                engine4heroes::Blit( descScrollTop, display, descScrollRailX, descScrollRailY );
                engine4heroes::Blit( descScrollBottom, display, descScrollRailX, descScrollRailY + descScrollTopHeight );
            }

            // Scrollbar rebuilt from scratch, anchored to the row list geometry (rowPosition: x+30, y+85, 34px/row)
            // instead of the unreliable marker 35 offset, which was causing out-of-bounds rendering.
            constexpr int32_t scrollCapWidth = 39; // Actual sprite width of top/middle/bottom pieces.
            constexpr int32_t scrollTopHeight = 50;
            constexpr int32_t scrollBottomHeight = 56;
            constexpr int32_t scrollThumbWidth = 21;
            constexpr int32_t scrollThumbHeight = 27;
            // Reference screenshot shows the scrollbar spanning from the header icon row down to the
            // last data row's bottom border: measured header top at y+30, last row bottom at y+421.
            constexpr int32_t scrollTrackTotalHeight = 391; // 421 - 30
            constexpr int32_t scrollMiddleHeight = scrollTrackTotalHeight - scrollTopHeight - scrollBottomHeight;
            // Centered in the gap between the version-icon column (~x+725) and the dialog's right border (~x+775).
            const int32_t scrollRailX = x + 748;
            const int32_t scrollRailY = y + 30;
            const engine4heroes::Rect scrollTopArea{ scrollRailX, scrollRailY, scrollCapWidth, scrollTopHeight };
            const engine4heroes::Rect scrollBottomArea{ scrollRailX, scrollRailY + scrollTopHeight + scrollMiddleHeight, scrollCapWidth, scrollBottomHeight };
            const bool scrollTopPressed = events.isMouseLeftButtonPressedAndHeldInArea( scrollTopArea );
            const bool scrollBottomPressed = events.isMouseLeftButtonPressedAndHeldInArea( scrollBottomArea );

            const auto & scrollTop = Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, scrollTopPressed ? 4 : 5 );
            const auto & scrollMiddle = Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, 0 );
            const auto & scrollBottom = Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, scrollBottomPressed ? 1 : 2 );
            const auto & scrollThumb = Assets::getImage( ImageId::LAYERS_VERTICAL_SCROLL, 3 );

            engine4heroes::Blit( scrollTop, display, scrollRailX, scrollRailY );
            tileDialogPart( scrollMiddle, { scrollRailX, scrollRailY + scrollTopHeight, scrollCapWidth, scrollMiddleHeight }, display );
            engine4heroes::Blit( scrollBottom, display, scrollRailX, scrollRailY + scrollTopHeight + scrollMiddleHeight );

            const int32_t thumbTravel = scrollMiddleHeight - scrollThumbHeight;
            const int32_t thumbY = scrollRailY + scrollTopHeight + ( maxFirst ? first * thumbTravel / maxFirst : 0 );
            engine4heroes::Blit( scrollThumb, display, scrollRailX + ( scrollCapWidth - scrollThumbWidth ) / 2 - 1, thumbY );

            const std::array<std::pair<uint32_t, const char *>, 3> buttons{ { { 3, "Cancel" }, { 10, "Details" }, { 5, "Next" } } };
            for ( const auto & [index, label] : buttons ) {
                const auto position = drawAtMarker( index );
                const bool enabled = index == 3 || selected >= 0;
                const engine4heroes::Rect area{ position.x, position.y, 166, 40 };
                const bool pressed = enabled && events.isMouseLeftButtonPressedAndHeldInArea( area );
                engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_LARGE_BUTTON, enabled ? ( pressed ? 2 : 4 ) : 0 ), display, position.x, position.y );
                const engine4heroes::Text text{ label, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                text.draw( position.x + ( pressed ? 2 : 0 ), position.y + 11 + ( pressed ? 2 : 0 ), 166, display );
            }
            display.render();
        };

        redraw();
        if ( preview ) {
            engine4heroes::save( display, "scenario-preview.png" );
            showScenarioColumnFilterDialog( true );
            return false;
        }
        while ( events.HandleEvents( true, true ) ) {
            const auto mouse = events.getMouseCursorPos();
            if ( !dragging && events.isMouseLeftButtonPressedInArea( { x, y, background.width(), 25 } ) ) {
                dragging = true;
                dragOffset = mouse - engine4heroes::Point{ x, y };
            }
            if ( dragging && events.isMouseLeftButtonPressed() ) {
                x = std::clamp( mouse.x - dragOffset.x, 0, std::max( 0, display.width() - background.width() ) );
                y = std::clamp( mouse.y - dragOffset.y, 0, std::max( 0, display.height() - background.height() ) );
            }
            if ( events.isMouseLeftButtonReleased() )
                dragging = false;

            for ( size_t icon = 0; icon < headerNormal.size(); ++icon ) {
                if ( columnVisible[icon] && events.MouseClickLeft( headerArea( icon ) ) ) {
                    ascending = sortColumn == static_cast<int>( icon ) ? !ascending : true;
                    sortColumn = static_cast<int>( icon );
                    first = 0;
                    rebuildFilter();
                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                }
            }
            if ( events.MouseClickLeft( { x + 30, y + 30, 450, 49 } ) ) {
                ascending = sortColumn == -1 ? !ascending : true;
                sortColumn = -1;
                first = 0;
                rebuildFilter();
            }

            for ( int32_t row = 0; row < rowCount && first + row < static_cast<int32_t>( filteredScenarios.size() ); ++row ) {
                const auto marker = rowPosition( row );
                if ( events.MouseClickLeft( { marker.x, marker.y, 712, 26 } ) ) {
                    selected = filteredScenarios[first + row];
                    descriptionScroll = 0;
                }
            }
            // Must match the constants used when rendering the scrollbar above.
            constexpr int32_t scrollCapWidth = 39;
            constexpr int32_t scrollTopHeight = 50;
            constexpr int32_t scrollBottomHeight = 56;
            constexpr int32_t scrollThumbHeight = 27;
            constexpr int32_t scrollTrackTotalHeight = 391;
            constexpr int32_t scrollMiddleHeight = scrollTrackTotalHeight - scrollTopHeight - scrollBottomHeight;
            constexpr int32_t scrollThumbTravel = scrollMiddleHeight - scrollThumbHeight;
            const int32_t scrollRailX = x + 748;
            const int32_t scrollRailY = y + 30;
            if ( events.isMouseWheelUpInArea( { scrollRailX, scrollRailY, scrollCapWidth, scrollTrackTotalHeight } ) )
                first = std::max( 0, first - 1 );
            if ( events.isMouseWheelDownInArea( { scrollRailX, scrollRailY, scrollCapWidth, scrollTrackTotalHeight } ) )
                first = std::min( maxFirst, first + 1 );
            // The list's scroll bar (heroes4.exe t_scrollbar): arrows on press and held, a page on the track, the thumb dragged.
            listScroll.setGeometry( { scrollRailX, scrollRailY, scrollCapWidth, scrollTopHeight },
                                    { scrollRailX, scrollRailY + scrollTopHeight + scrollMiddleHeight, scrollCapWidth, scrollBottomHeight },
                                    { scrollRailX, scrollRailY + scrollTopHeight, scrollCapWidth, scrollMiddleHeight }, scrollMiddleHeight - scrollThumbTravel, true );
            listScroll.setRange( 0, maxFirst );
            listScroll.setValue( first );
            listScroll.handle( events );
            first = listScroll.value();

            // Description box scrolling: recompute how many lines the current description wraps
            // into (same wrap width as rendering) so wheel/drag input can be clamped correctly.
            if ( selected >= 0 ) {
                const auto descriptionInner = drawAtMarker( 8 );
                constexpr int32_t descWrapWidth = 460;
                constexpr int32_t descVisibleLines = 5;
                int32_t descLineCount = 0;
                {
                    std::istringstream words( scenarios[selected].info.description );
                    std::string word, line;
                    while ( words >> word ) {
                        engine4heroes::Text candidate{ line.empty() ? word : line + " " + word, { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                        if ( !line.empty() && candidate.width() > descWrapWidth ) {
                            ++descLineCount;
                            line.clear();
                        }
                        if ( !line.empty() ) line += " ";
                        line += word;
                    }
                    if ( !line.empty() ) ++descLineCount;
                }
                const int32_t descMaxScroll = std::max( 0, descLineCount - descVisibleLines );
                if ( descMaxScroll > 0 ) {
                    constexpr int32_t descScrollCapWidth = 39;
                    constexpr int32_t descScrollTopHeight = 50;
                    constexpr int32_t descScrollBottomHeight = 56;
                    const int32_t descScrollRailX = descriptionInner.x + 480;
                    const int32_t descScrollRailY = descriptionInner.y + 5;
                    const engine4heroes::Rect descScrollArea{ descScrollRailX, descScrollRailY, descScrollCapWidth, descScrollTopHeight + descScrollBottomHeight };
                    if ( events.isMouseWheelUpInArea( descScrollArea ) )
                        descriptionScroll = std::max( 0, descriptionScroll - 1 );
                    if ( events.isMouseWheelDownInArea( descScrollArea ) )
                        descriptionScroll = std::min( descMaxScroll, descriptionScroll + 1 );
                    // Its two arrows (no track): on press and held, as every scroll bar's.
                    descriptionScrollInput.setGeometry( { descScrollRailX, descScrollRailY, descScrollCapWidth, descScrollTopHeight },
                                                        { descScrollRailX, descScrollRailY + descScrollTopHeight, descScrollCapWidth, descScrollBottomHeight },
                                                        { descScrollRailX, descScrollRailY + descScrollTopHeight, descScrollCapWidth, 0 }, 0, true );
                    descriptionScrollInput.setRange( 0, descMaxScroll );
                    descriptionScrollInput.setValue( descriptionScroll );
                    descriptionScrollInput.handle( events );
                    descriptionScroll = descriptionScrollInput.value();
                }
            }

            const auto cancel = drawAtMarker( 3 );
            const auto details = drawAtMarker( 10 );
            const auto next = drawAtMarker( 5 );
            if ( events.MouseClickLeft( { cancel.x, cancel.y, 166, 40 } ) || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                engine4heroes::Copy( snapshot, display );
                display.render();
                return false;
            }
            if ( selected >= 0 && events.MouseClickLeft( { details.x, details.y, 166, 40 } ) )
                showScenarioColumnFilterDialog();
            if ( selected >= 0 && !scenarios[selected].isFolder && events.MouseClickLeft( { next.x, next.y, 166, 40 } ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                // Next opens the player setup screen; Back there returns to this list.
                const std::optional<Game::GameSetup> setup = showScenarioSetupDialog( scenarios[selected].info );
                if ( !setup ) {
                    redraw();
                    continue;
                }
                try {
                    const Game::AdventureMapResult result = Game::showAdventureMap( scenarios[selected].path, Game::newGameSeed(), &*setup );
                    if ( result == Game::AdventureMapResult::Quit )
                        return true;
                    if ( result == Game::AdventureMapResult::MainMenu ) {
                        engine4heroes::Copy( snapshot, display );
                        display.render();
                        return false;
                    }
                    engine4heroes::Copy( snapshot, display );
                }
                catch ( const std::exception & ex ) {
                    showMessageDialog( std::string( "Unable to start this scenario: " ) + ex.what(), false );
                }
            }
            redraw();
        }
        return true;
    }
}

namespace Game
{
    bool chooseGameToLoad( GameSave::State & state )
    {
        const std::optional<GameSave::State> loaded = showSavedGameDialog( SavedGameDialogMode::Load );
        if ( !loaded )
            return false;
        state = *loaded;
        return true;
    }

    void reportUnreadableSave( const GameSave::State & state )
    {
        if ( state.scenarioId == "legacy-h4s" )
            showMessageDialog( "This original Heroes IV save is valid, but restoring its game state is not supported yet.", false );
        else
            showMessageDialog( "This saved game was made by an older version of the engine and cannot be restored.", false );
    }

    bool showLoadGameDialog()
    {
        GameSave::State loaded;
        if ( !chooseGameToLoad( loaded ) )
            return false;
        if ( !Game::isWholeGameSave( loaded.payload ) ) {
            reportUnreadableSave( loaded );
            return false;
        }
        // SAVE_PLAN S1: the game from where it was saved; the menu comes back when it ends.
        try {
            return Game::resumeAdventureMap( loaded.payload ) == Game::AdventureMapResult::Quit;
        }
        catch ( const std::exception & ex ) {
            showMessageDialog( std::string( "Unable to load this game: " ) + ex.what(), false );
        }
        return false;
    }

    bool showSaveGameDialog( const GameSave::State & state )
    {
        return showSavedGameDialog( SavedGameDialogMode::Save, &state ).has_value();
    }

    bool confirmEndTurnWithMovementLeft( const std::function<void()> & updateBackground )
    {
        // strings.text movement_left.misc (heroes4.exe FUN_004B2930 asks it when the reminder is on).
        return showMessageDialog( "One or more of your armies can still move today.  Are you sure you want to end your turn?", true, false, true, updateBackground );
    }

    bool confirmDismissCreatures()
    {
        // strings.text dismiss_creature.misc, asked by the army screen's Dismiss (FUN_005382E0:
        // FUN_00844F60(text, 1, 0)) - the same t_basic_dialog question as the movement reminder,
        // centred on the army screen rather than at the cursor.
        return showMessageDialog( "Are you sure you want to dismiss these creatures?", true, false, true );
    }

    bool confirmLeaveSanctuary( const std::string & text )
    {
        return showMessageDialog( text, true, false, true );
    }

    void showInformationMessage( const std::string & text, const bool preview )
    {
        showMaterialsDialog( {}, text, {}, {}, preview, {} );
    }

    int32_t showSpellTargetDialog( const std::string & titleFormat, const std::vector<SpellTarget> & targets )
    {
        // heroes4.exe t_dialog_adv_spell_target (ADVENTURE_MAP.md §59b; ctor FUN_00506B10, body FUN_0066AEE0): layers.dialog.healing_target holds one
        // entry's markers (portrait, name, health, ...) plus the title and the two buttons; the entries fill two columns row by row (next_column / next_line
        // are the steps) and the buttons drop by the rows below the first. Clicking an entry selects it and puts its name in the title.
        if ( targets.empty() )
            return -1;
        const std::vector<uint8_t> data = Assets::getRawResource( "layers.dialog.healing_target.h4d" );
        std::vector<std::string> names;
        const std::vector<engine4heroes::Sprite> markers = data.empty() ? std::vector<engine4heroes::Sprite>{} : File::getImages( "layers.dialog.healing_target.h4d", data, &names );
        const auto marker = [&]( const char * name ) {
            for ( size_t i = 0; i < markers.size() && i < names.size(); ++i )
                if ( names[i] == name )
                    return engine4heroes::Rect{ markers[i].x(), markers[i].y(), markers[i].width(), markers[i].height() };
            return engine4heroes::Rect{};
        };
        const engine4heroes::Rect portraitArea = marker( "portrait" ), nameArea = marker( "name" ), healthArea = marker( "health" ), titleArea = marker( "title" );
        const engine4heroes::Rect okArea = marker( "ok_button" ), cancelArea = marker( "cancel_button" );
        const int32_t rowStep = marker( "next_line" ).y - portraitArea.y;
        const int32_t columnStep = marker( "next_column" ).x - portraitArea.x;
        if ( rowStep <= 0 || columnStep <= 0 )
            return -1;

        auto & display = engine4heroes::Display::instance();
        auto & eventHandler = LocalEvent::Get();
        engine4heroes::Image snapshot;
        engine4heroes::Copy( display, snapshot );

        const int32_t count = static_cast<int32_t>( targets.size() );
        const int32_t rows = ( count + 1 ) / 2;
        const int32_t columns = count > 1 ? 2 : 1;
        constexpr int32_t margin = 10;
        const int32_t contentWidth = std::max( { titleArea.x + titleArea.width, okArea.x + okArea.width, ( columns - 1 ) * columnStep + nameArea.x + nameArea.width } );
        const int32_t contentHeight = std::max( okArea.y + okArea.height, cancelArea.y + cancelArea.height ) + ( rows - 1 ) * rowStep;
        const int32_t dialogWidth = contentWidth + 2 * margin;
        const int32_t dialogHeight = contentHeight + 2 * margin;
        const int32_t dialogX = ( display.width() - dialogWidth ) / 2;
        const int32_t dialogY = ( display.height() - dialogHeight ) / 2;
        const int32_t originX = dialogX + margin;
        const int32_t originY = dialogY + margin;

        engine4heroes::Button cancelButton{ ImageId::LAYERS_BUTTON_CANCEL, 3, 2 };
        engine4heroes::Button okayButton{ ImageId::LAYERS_BUTTON_OK, 3, 2 };
        const int32_t buttonsY = originY + ( rows - 1 ) * rowStep;
        cancelButton.setPosition( originX + cancelArea.x + ( cancelArea.width - 76 ) / 2, buttonsY + cancelArea.y );
        okayButton.setPosition( originX + okArea.x + ( okArea.width - 76 ) / 2, buttonsY + okArea.y );

        int32_t selected = 0;
        const auto entryOrigin = [&]( const int32_t index ) { return engine4heroes::Point{ originX + ( index % 2 ) * columnStep, originY + ( index / 2 ) * rowStep }; };
        const auto entryArea = [&]( const int32_t index ) {
            const engine4heroes::Point at = entryOrigin( index );
            return engine4heroes::Rect{ at.x + portraitArea.x, at.y + portraitArea.y, nameArea.x + nameArea.width - portraitArea.x, portraitArea.height };
        };
        const auto redraw = [&]() {
            engine4heroes::Copy( snapshot, display );
            drawGenericDialog( dialogX, dialogY, dialogWidth, dialogHeight, display );
            std::string titleText = titleFormat;
            for ( size_t at = titleText.find( "%hero_name" ); at != std::string::npos; at = titleText.find( "%hero_name", at ) )
                titleText.replace( at, 10, targets[static_cast<size_t>( selected )].name );
            const engine4heroes::Text title{ titleText, { engine4heroes::FontSize::ADVENTURE_MESSAGE, engine4heroes::FontColor::GRAY } };
            title.draw( originX + titleArea.x, originY + titleArea.y + 4, titleArea.width, display );
            for ( int32_t i = 0; i < count; ++i ) {
                const SpellTarget & target = targets[static_cast<size_t>( i )];
                const engine4heroes::Point at = entryOrigin( i );
                const engine4heroes::Rect area = entryArea( i );
                if ( i == selected && target.ring == nullptr ) {
                    engine4heroes::Fill( display, area.x - 3, area.y - 3, area.width + 6, 2, 0xFF40B0D8u );
                    engine4heroes::Fill( display, area.x - 3, area.y + area.height + 1, area.width + 6, 2, 0xFF40B0D8u );
                    engine4heroes::Fill( display, area.x - 3, area.y - 3, 2, area.height + 6, 0xFF40B0D8u );
                    engine4heroes::Fill( display, area.x + area.width + 1, area.y - 3, 2, area.height + 6, 0xFF40B0D8u );
                }
                if ( target.ring != nullptr ) {
                    const engine4heroes::Sprite & ring = i == selected && target.ringHighlight != nullptr ? *target.ringHighlight : *target.ring;
                    const int32_t ringX = at.x + portraitArea.x + ( portraitArea.width - ring.width() ) / 2;
                    const int32_t ringY = at.y + portraitArea.y + ( portraitArea.height - ring.height() ) / 2;
                    if ( target.portrait != nullptr && !target.portrait->empty() )
                        engine4heroes::Blit( *target.portrait, display, ringX + target.portraitInRing.x, ringY + target.portraitInRing.y );
                    engine4heroes::Blit( ring, display, ringX, ringY );
                }
                else                 if ( target.portrait != nullptr && !target.portrait->empty() )
                    engine4heroes::Blit( *target.portrait, display, at.x + portraitArea.x + ( portraitArea.width - target.portrait->width() ) / 2,
                                         at.y + portraitArea.y + ( portraitArea.height - target.portrait->height() ) / 2 );
                const engine4heroes::Text name{ target.name, { engine4heroes::FontSize::ADVENTURE_MESSAGE, engine4heroes::FontColor::GRAY } };
                name.draw( at.x + nameArea.x, at.y + nameArea.y + 2, display );
                const engine4heroes::Text health{ target.health, { engine4heroes::FontSize::ADVENTURE_MESSAGE, engine4heroes::FontColor::GRAY } };
                health.draw( at.x + healthArea.x, at.y + healthArea.y + 2, display );
            }
            cancelButton.draw( display );
            okayButton.draw( display );
            display.render();
        };
        redraw();
        // Headless: H4_TEST_TARGET_SHOT=<png> saves the dialog and picks the first entry.
        if ( const char * shot = std::getenv( "H4_TEST_TARGET_SHOT" ) ) {
            engine4heroes::save( display, shot );
            return 0;
        }
        bool mouseWasDown = false;
        while ( eventHandler.HandleEvents( true, true ) ) {
            const bool mouseDown = eventHandler.isMouseLeftButtonPressed();
            if ( mouseDown && !mouseWasDown ) {
                if ( eventHandler.isMouseLeftButtonPressedInArea( cancelButton.area() ) || eventHandler.isMouseLeftButtonPressedInArea( okayButton.area() ) )
                    AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                for ( int32_t i = 0; i < count; ++i )
                    if ( i != selected && eventHandler.isMouseLeftButtonPressedInArea( entryArea( i ) ) ) {
                        selected = i;
                        redraw();
                    }
            }
            mouseWasDown = mouseDown;
            bool hoverChanged = false;
            for ( auto * button : { &cancelButton, &okayButton } )
                hoverChanged |= button->setReleaseIndex( eventHandler.isMouseCursorPosInArea( button->area() ) ? 1 : 3 );
            if ( hoverChanged )
                redraw();
            cancelButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( cancelButton.area() ) );
            okayButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( okayButton.area() ) );
            if ( eventHandler.MouseClickLeft( cancelButton.area() ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                engine4heroes::Copy( snapshot, display );
                display.render();
                return -1;
            }
            if ( eventHandler.MouseClickLeft( okayButton.area() ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) {
                engine4heroes::Copy( snapshot, display );
                display.render();
                return selected;
            }
        }
        return -1;
    }

    bool confirmReturnToMainMenu( const std::function<void()> & updateBackground )
    {
        return showMessageDialog( "Are you sure you want to return to the Main Menu? Your current game will be lost.", true, false, true, updateBackground );
    }

    void showAdventureMessage( const std::string & title, const std::string & message, const std::vector<std::pair<int32_t, int32_t>> & materials,
                               const std::vector<std::string> & artifacts, const std::function<void()> & updateBackground )
    {
        showMaterialsDialog( title, message, materials, artifacts, false, updateBackground );
    }

    std::string artifactPresentationProblem( const std::string & artifact )
    {
        std::string problem;
        if ( findArtifactText( artifact ) == nullptr )
            problem = "no table.artifacts row";
        if ( findArtifactIcon( artifact ).empty() )
            problem += std::string( problem.empty() ? "" : ", " ) + "no icon";
        if ( const ArtifactText * text = findArtifactText( artifact ); text != nullptr && text->pickUpText.empty() )
            problem += std::string( problem.empty() ? "" : ", " ) + "no pick-up text";
        return problem;
    }

    engine4heroes::Sprite artifactIcon( const std::string & artifact )
    {
        return findArtifactIcon( artifact );
    }

    std::string artifactPickUpText( const std::string & artifact )
    {
        const ArtifactText * text = findArtifactText( artifact );
        return text != nullptr ? text->pickUpText : std::string();
    }

    std::string artifactHelpText( const std::string & artifact )
    {
        const ArtifactText * text = findArtifactText( artifact );
        return text != nullptr ? text->helpText : std::string();
    }

    std::string artifactKeyword( const std::string & artifact )
    {
        const ArtifactText * text = findArtifactText( artifact );
        return text != nullptr ? text->keyword : std::string();
    }

    std::string artifactSlotName( const std::string & artifact )
    {
        const ArtifactText * text = findArtifactText( artifact );
        return text != nullptr ? text->slot : std::string();
    }

    std::string spellArtifact( const std::string & artifact, const int32_t spell )
    {
        return artifact.substr( 0, artifact.find( '|' ) ) + "|" + std::to_string( spell );
    }

    int32_t artifactSpell( const std::string & artifact )
    {
        const size_t bar = artifact.find( '|' );
        return bar == std::string::npos ? -1 : std::atoi( artifact.c_str() + bar + 1 );
    }

    int32_t artifactCost( const std::string & artifact )
    {
        const ArtifactText * text = findArtifactText( artifact );
        const int32_t cost = text != nullptr ? text->cost : 0;
        const int32_t spell = artifactSpell( artifact );
        if ( text == nullptr || spell < 0 )
            return cost;
        // A parchment's or scroll's price (FUN_00548710 -> FUN_0085F2F0): the higher of its Cost and
        // table.spell_artifact_costs' for its spell's level (Artifact type, Spell Level, Cost; FUN_0085F0C0, a level
        // the table lacks: 500 for level 1, else twice the level below).
        static const std::map<std::string, std::array<int32_t, 5>> costs = []() {
            std::map<std::string, std::array<int32_t, 5>> result;
            const std::vector<uint8_t> data = Assets::getRawResource( "table.spell_artifact_costs.h4d" );
            if ( data.size() >= 4 ) {
                ROStreamBuf stream( data );
                const uint32_t count = stream.getLE32();
                for ( uint32_t row = 0; row < count && !stream.fail(); ++row ) {
                    const uint16_t cellCount = stream.getLE16();
                    std::vector<std::string> cells;
                    for ( uint16_t cell = 0; cell < cellCount && !stream.fail(); ++cell ) {
                        const uint16_t length = stream.getLE16();
                        cells.push_back( length == 0 ? std::string() : stream.getString( length ) );
                    }
                    const int32_t level = cells.size() >= 3 ? std::atoi( cells[1].c_str() ) : 0;
                    if ( level >= 1 && level <= 5 )
                        result[looseKey( cells[0] )][static_cast<size_t>( level - 1 )] = std::atoi( cells[2].c_str() );
                }
            }
            for ( const char * type : { "parchment", "scroll" } ) {
                std::array<int32_t, 5> & levels = result[type];
                for ( size_t level = 0; level < levels.size(); ++level )
                    if ( levels[level] == 0 )
                        levels[level] = level == 0 ? 500 : levels[level - 1] * 2;
            }
            return result;
        }();
        const auto found = costs.find( looseKey( text->keyword ) );
        if ( found == costs.end() )
            return cost;
        const int32_t level = std::clamp( Spells::info( spell ).level, 1, 5 );
        return std::max( cost, found->second[static_cast<size_t>( level - 1 )] );
    }

    std::string artifactDisplayName( const std::string & artifact, const bool withArticle )
    {
        if ( const ArtifactText * text = findArtifactText( artifact ) ) {
            std::string name = withArticle ? text->nameWithArticle : text->name;
            // "Parchment of %spell_name".
            if ( const int32_t spell = artifactSpell( artifact ); spell >= 0 )
                for ( size_t at = name.find( "%spell_name" ); at != std::string::npos; at = name.find( "%spell_name" ) )
                    name.replace( at, std::string( "%spell_name" ).size(), Spells::info( spell ).name );
            if ( !name.empty() )
                return name;
        }
        // No table row: the model name, and a guessed article.
        const std::string name = artifact.substr( artifact.rfind( '.' ) + 1 );
        if ( !withArticle )
            return name;
        const bool vowel = !name.empty() && std::string( "AEIOUaeiou" ).find( name.front() ) != std::string::npos;
        return ( vowel ? "an " : "a " ) + name;
    }

    void showAdventureStatMessage( const std::string & title, const std::string & message, const std::vector<AdventureStat> & stats,
                                   const std::function<void()> & updateBackground )
    {
        showMaterialsDialog( title, message, {}, {}, false, updateBackground, false, stats );
    }

    void showScriptMessage( const std::string & message, const std::vector<std::pair<int32_t, int32_t>> & materials, const std::vector<std::string> & artifacts,
                            const std::vector<AdventureStat> & stats, const std::vector<MessagePicture> & pictures )
    {
        showMaterialsDialog( "", message, materials, artifacts, false, {}, false, stats, pictures );
    }

    void showAdventurePictureMessage( const std::string & title, const std::string & message, const std::vector<MessagePicture> & pictures,
                                      const std::function<void()> & updateBackground )
    {
        showMaterialsDialog( title, message, {}, {}, false, updateBackground, false, {}, pictures );
    }

    bool askAdventureStatQuestion( const std::string & title, const std::string & message, const std::vector<AdventureStat> & stats,
                                   const std::function<void()> & updateBackground )
    {
        return showMaterialsDialog( title, message, {}, {}, false, updateBackground, true, stats );
    }

    // 🟡 FUN_0075D210 builds the icon in a 52 px window (FUN_007A2FB0 picks the set by that height);
    // the 44 px set is used here, the size every other message icon has.
    AdventureStat luckStat( const int32_t amount )
    {
        const int32_t shown = std::clamp( amount, -10, 10 );
        return { std::to_string( shown ) + " Luck", amount, "", ( amount >= 0 ? "+" : "" ) + std::to_string( amount ), "layers.icons.morale.44.h4d" };
    }

    AdventureStat moraleStat( const int32_t amount )
    {
        const int32_t shown = std::clamp( amount, -10, 10 );
        return { std::to_string( shown ) + " Morale", amount, "", ( amount >= 0 ? "+" : "" ) + std::to_string( amount ), "layers.icons.morale.44.h4d" };
    }

    bool askAdventureQuestion( const std::string & title, const std::string & message, const std::vector<std::pair<int32_t, int32_t>> & materials,
                               const std::function<void()> & updateBackground )
    {
        return showMaterialsDialog( title, message, materials, {}, false, updateBackground, true );
    }

    void showRightClickHelp( const std::string & text, const int32_t anchorX, const int32_t anchorY, const std::string & previewPath )
    {
        showRightClickHelp( text, anchorX, anchorY, std::vector<HelpPicture>{}, previewPath );
    }

    void showRightClickHelp( const std::string & text, const int32_t anchorX, const int32_t anchorY, const std::vector<HelpPicture> & pictures,
                             const std::string & previewPath )
    {
        if ( text.empty() )
            return;
        auto & display = engine4heroes::Display::instance();
        auto & eventHandler = LocalEvent::Get();
        engine4heroes::Image snapshot;
        engine4heroes::Copy( display, snapshot );

        // FUN_00844FD0: the first letter capitalised (FUN_008E135E).
        std::string message = text;
        message[0] = static_cast<char>( std::toupper( static_cast<unsigned char>( message[0] ) ) );
        constexpr int32_t lineHeight = 18;
        const engine4heroes::FontType font{ engine4heroes::FontSize::ADVENTURE_MESSAGE, engine4heroes::FontColor::GRAY };
        const int32_t textWidth = fitTextWidth( message, font, lineHeight, 0, display.width() - 150 );
        const std::vector<std::string> lines = wrapWords( message, font, textWidth );
        const int32_t textHeight = std::min( static_cast<int32_t>( lines.size() ) * lineHeight, display.height() - 200 );
        const LayerFrame scroll = getLayerFrame( textHeight < 60 ? ImageId::LAYERS_DIALOG_TITLE : ImageId::LAYERS_TEXT_BACKGROUND_LARGE );
        const int32_t scrollWidth = scroll.padLeft + textWidth + scroll.padRight;
        const int32_t scrollHeight = scroll.padTop + textHeight + scroll.padBottom;
        const LayerFrame frame = getLayerFrame( ImageId::LAYERS_DIALOG_GENERIC );
        // K3b: the pictures' row - each picture over its caption, 10 px apart and 10 px under the message (🟡 the spacing is
        // the message dialogs' own, not traced for the right-click one).
        const engine4heroes::FontType captionFont{ engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY };
        int32_t rowWidth = 0, rowHeight = 0;
        std::vector<int32_t> cellWidths;
        for ( const HelpPicture & picture : pictures ) {
            const int32_t captionWidth = picture.caption.empty() ? 0 : engine4heroes::Text( picture.caption, captionFont ).width();
            const int32_t cell = std::max( picture.sprite.width(), std::min( captionWidth, 140 ) );
            cellWidths.push_back( cell );
            rowWidth += cell + ( rowWidth > 0 ? 10 : 0 );
            rowHeight = std::max( rowHeight, picture.sprite.height() + ( picture.caption.empty() ? 0 : lineHeight + 2 ) );
        }
        const int32_t rowSpace = pictures.empty() ? 0 : rowHeight + 10;
        // No title and no button: the frame's padding around the message alone. 🟡 Whether the
        // layout's 10 px gap after the message stays when no row follows it is not traced; left out.
        const int32_t width = frame.padLeft + std::max( scrollWidth, rowWidth ) + frame.padRight;
        const int32_t height = frame.padTop + scrollHeight + rowSpace + frame.padBottom;
        // FUN_005595D0( 0, 0, screen, 1, 0, 0 ) on a parent at the anchor: centred across it, the
        // top at it, then kept on the screen (FUN_008CD890).
        const int32_t x = std::clamp( anchorX - width / 2, 0, std::max( 0, display.width() - width ) );
        const int32_t y = std::clamp( anchorY, 0, std::max( 0, display.height() - height ) );
        drawLayerFrame( frame, { x, y, width, height }, display );
        const int32_t scrollX = x + frame.padLeft + ( width - frame.padLeft - frame.padRight - scrollWidth ) / 2;
        const int32_t scrollY = y + frame.padTop;
        drawLayerFrame( scroll, { scrollX, scrollY, scrollWidth, scrollHeight }, display );
        for ( size_t i = 0; i < lines.size() && static_cast<int32_t>( i ) * lineHeight < textHeight; ++i )
            engine4heroes::Text{ lines[i], font }.draw( scrollX + scroll.padLeft, scrollY + scroll.padTop + static_cast<int32_t>( i ) * lineHeight, textWidth, display );
        int32_t cellX = x + frame.padLeft + ( width - frame.padLeft - frame.padRight - rowWidth ) / 2;
        const int32_t rowY = scrollY + scrollHeight + 10;
        for ( size_t i = 0; i < pictures.size(); ++i ) {
            const HelpPicture & picture = pictures[i];
            engine4heroes::Blit( picture.sprite, display, cellX + ( cellWidths[i] - picture.sprite.width() ) / 2, rowY );
            if ( !picture.caption.empty() )
                engine4heroes::Text{ picture.caption, captionFont }.draw( cellX, rowY + picture.sprite.height() + 2, cellWidths[i], display );
            cellX += cellWidths[i] + 10;
        }
        if ( !previewPath.empty() ) {
            engine4heroes::save( display, previewPath );
            engine4heroes::Copy( snapshot, display );
            return;
        }
        display.render();
        // It stays while the right button is held.
        while ( eventHandler.HandleEvents( true, true ) ) {
            if ( ( SDL_GetMouseState( nullptr, nullptr ) & SDL_BUTTON_MASK( SDL_BUTTON_RIGHT ) ) == 0 )
                break;
        }
        engine4heroes::Copy( snapshot, display );
        display.render();
    }

    int32_t showSplitDialog( const std::string & title, const engine4heroes::Sprite * creature, const int32_t sourceCount, const int32_t destCount,
                             const int32_t anchorX, const int32_t anchorY, const std::string & previewPath, const CreatureBoxPainter & paintBox )
    {
        auto & display = engine4heroes::Display::instance();
        auto & eventHandler = LocalEvent::Get();
        // The split dialog moves (heroes4.exe t_split_creatures_dialog; game_window_layer.h).
        Game::WindowLayer windowLayer;
        // layers.dialog.split_creatures.h4d: frame (561x432), Background, title, left_box /
        // right_box (the two stacks), source_number / dest_number, scrollbar, ok_button,
        // cancel_button - all placed by their own offsets.
        std::map<std::string, engine4heroes::Sprite> layers;
        {
            const std::string resource = "layers.dialog.split_creatures.h4d";
            const std::vector<uint8_t> data = Assets::getRawResource( resource );
            std::vector<std::string> names;
            std::vector<engine4heroes::Sprite> images = data.empty() ? std::vector<engine4heroes::Sprite>{} : File::getImages( resource, data, &names );
            for ( size_t i = 0; i < images.size() && i < names.size(); ++i ) {
                std::string name = names[i];
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                layers[name] = std::move( images[i] );
            }
        }
        const auto layer = [&layers]( const char * name ) -> const engine4heroes::Sprite * {
            const auto found = layers.find( name );
            return found == layers.end() ? nullptr : &found->second;
        };
        const engine4heroes::Sprite * frameArt = layer( "frame" );
        if ( frameArt == nullptr )
            return -1;
        const auto rectOf = [&]( const char * name ) {
            const engine4heroes::Sprite * piece = layer( name );
            return piece == nullptr ? engine4heroes::Rect{ 0, 0, 0, 0 } : engine4heroes::Rect{ piece->x(), piece->y(), piece->width(), piece->height() };
        };

        // FUN_00872EF0: the total is shared between the two stacks, each keeping at least one (the
        // validate handler's defaults, both 1); the right one starts with what it has, clamped.
        const int32_t total = sourceCount + destCount;
        const int32_t minimum = 1;
        const int32_t maximum = std::max( minimum, total - 1 );
        int32_t dest = std::clamp( destCount, minimum, maximum );
        const int32_t page = ( maximum - minimum + 4 ) / 5; // the scrollbar's page (FUN_00872EF0 +0x110)

        // Its bottom centre at the cursor, kept on the screen (FUN_008D1470 / FUN_008CD890).
        const int32_t width = frameArt->x() + frameArt->width();
        const int32_t height = frameArt->y() + frameArt->height();
        const int32_t x = std::clamp( anchorX - width / 2, 0, std::max( 0, display.width() - width ) );
        const int32_t y = std::clamp( anchorY - height, 0, std::max( 0, display.height() - height ) );

        engine4heroes::Image snapshot;
        engine4heroes::Copy( display, snapshot );
        const engine4heroes::Rect okArea = rectOf( "ok_button" );
        const engine4heroes::Rect cancelArea = rectOf( "cancel_button" );
        engine4heroes::Button okayButton{ ImageId::LAYERS_BUTTON_OK, 3, 2 };
        okayButton.setPosition( x + okArea.x, y + okArea.y );
        engine4heroes::Button cancelButton{ ImageId::LAYERS_BUTTON_CANCEL, 3, 2 };
        cancelButton.setPosition( x + cancelArea.x, y + cancelArea.y );

        // The scrollbar (FUN_0083AC10 on the "scrollbar" rectangle): layers.control.horizontal_scroll's
        // left button (52 px), its track - the 95 px Background repeated - and right button (56 px),
        // with the 28 px thumb across the track. 🟡 How the original stretches the track is not traced.
        const engine4heroes::Rect bar = rectOf( "scrollbar" );
        const engine4heroes::Rect leftArrow{ x + bar.x, y + bar.y, 52, 41 };
        const engine4heroes::Rect rightArrow{ x + bar.x + bar.width - 56, y + bar.y, 56, 41 };
        const engine4heroes::Rect track{ x + bar.x + 52, y + bar.y, std::max( 28, bar.width - 52 - 56 ), 40 };
        Game::ScrollInput scroll; // heroes4.exe's t_scrollbar handling
        scroll.setGeometry( leftArrow, rightArrow, track, 28, false );
        scroll.setRange( minimum, maximum );
        scroll.setPage( page );
        scroll.setValue( dest );
        const auto thumbX = [&]() { return track.x + scroll.thumbOffset(); };

        const auto redraw = [&]() {
            engine4heroes::Copy( snapshot, display );
            // The window is a "dialog.generic" 9-slice frame (its base FUN_00676FB0, as t_basic_dialog)
            // the size of the "frame" marker, with the layout's Background art (the title scroll, the
            // two boxes and the number scrolls) on it.
            drawLayerFrame( getLayerFrame( ImageId::LAYERS_DIALOG_GENERIC ), { x, y, width, height }, display );
            if ( const engine4heroes::Sprite * background = layer( "background" ) )
                engine4heroes::Blit( *background, display, x + background->x(), y + background->y() );
            // The title in the large font (Prose Antique 26), as the original's.
            // 🟡 Its font id in FUN_00872EF0 is not traced; matched to a screenshot of heroes4.exe.
            const engine4heroes::Rect titleArea = rectOf( "title" );
            const engine4heroes::Text titleText{ title, { engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY } };
            titleText.draw( x + titleArea.x + ( titleArea.width - titleText.width() ) / 2, y + titleArea.y + ( titleArea.height - titleText.height() ) / 2, display );
            // Each box shows the creature: its animated figures (FUN_00604F10's creature model
            // window, through paintBox), or the 82 px portrait.
            for ( int32_t i = 0; i < 2; ++i ) {
                const engine4heroes::Rect local = rectOf( i == 0 ? "left_box" : "right_box" );
                const engine4heroes::Rect area{ x + local.x, y + local.y, local.width, local.height };
                if ( paintBox && paintBox( i, area, true ) )
                    continue;
                if ( creature != nullptr && !creature->empty() )
                    engine4heroes::Blit( *creature, display, area.x + ( area.width - creature->width() ) / 2, area.y + ( area.height - creature->height() ) / 2 );
            }
            for ( const auto & [name, value] : { std::pair<const char *, int32_t>{ "source_number", total - dest }, { "dest_number", dest } } ) {
                const engine4heroes::Rect area = rectOf( name );
                const engine4heroes::Text number{ std::to_string( value ), { engine4heroes::FontSize::NORMAL, engine4heroes::FontColor::GRAY } };
                number.draw( x + area.x + ( area.width - number.width() ) / 2, y + area.y + ( area.height - number.height() ) / 2, display );
            }
            // The arrows as the options sliders: pressed while held, disabled at their end of the range
            // (Up_ 7 Released, 6 Pressed, 5 Disabled; Down_ 3, 2, 1).
            const uint32_t leftLook = dest <= minimum ? 5 : scroll.pressedArrow( eventHandler ) < 0 ? 6 : 7;
            const uint32_t rightLook = dest >= maximum ? 1 : scroll.pressedArrow( eventHandler ) > 0 ? 2 : 3;
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, leftLook ), display, leftArrow.x, leftArrow.y );
            for ( int32_t tx = track.x; tx < track.x + track.width; tx += 95 ) {
                const engine4heroes::Sprite & piece = Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, 0 );
                engine4heroes::Blit( piece, 0, 0, display, tx, track.y, std::min( piece.width(), track.x + track.width - tx ), piece.height() );
            }
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, rightLook ), display, rightArrow.x, rightArrow.y );
            engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_CONTROL_HORIZONTAL_SCROLL, 4 ), display, thumbX(), track.y + 2 );
            okayButton.draw( display );
            cancelButton.draw( display );
            display.render();
        };
        redraw();
        if ( !previewPath.empty() ) {
            engine4heroes::save( display, previewPath );
            engine4heroes::Copy( snapshot, display );
            return dest;
        }
        while ( eventHandler.HandleEvents( true, true ) ) {
            // The figures move on: only a box whose picture changed is redrawn.
            if ( paintBox ) {
                for ( int32_t i = 0; i < 2; ++i ) {
                    const engine4heroes::Rect local = rectOf( i == 0 ? "left_box" : "right_box" );
                    const engine4heroes::Rect area{ x + local.x, y + local.y, local.width, local.height };
                    if ( paintBox( i, area, false ) )
                        display.render( area );
                }
            }
            bool changed = false; // also when an arrow's pressed look changes
            if ( scroll.handle( eventHandler, &changed ) ) {
                dest = scroll.value();
                changed = true;
            }
            changed |= okayButton.setReleaseIndex( eventHandler.isMouseCursorPosInArea( okayButton.area() ) ? 1 : 3 );
            changed |= cancelButton.setReleaseIndex( eventHandler.isMouseCursorPosInArea( cancelButton.area() ) ? 1 : 3 );
            if ( changed )
                redraw();
            okayButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( okayButton.area() ) );
            cancelButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( cancelButton.area() ) );
            const bool okay = eventHandler.MouseClickLeft( okayButton.area() ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ENTER );
            const bool cancel = eventHandler.MouseClickLeft( cancelButton.area() ) || eventHandler.isKeyPressed( engine4heroes::Key::KEY_ESCAPE );
            if ( okay || cancel ) {
                engine4heroes::Copy( snapshot, display );
                display.render();
                return okay ? dest : -1;
            }
        }
        return -1;
    }

    engine4heroes::Rect drawHelpBalloon( const std::string & text, const int32_t mouseX, const int32_t mouseY )
    {
        auto & display = engine4heroes::Display::instance();
        if ( text.empty() )
            return { 0, 0, 0, 0 };
        // t_help_balloon (FUN_00727490, drawn by FUN_007277E0): the text in font size 17 - the
        // font table at 0x00A84798 gives prose antique 18 - wrapped to the screen width - 8, in a
        // box 8 px larger: a 1 px black edge around a (255,255,216) fill.
        constexpr int32_t lineHeight = 18;
        const engine4heroes::FontType font{ engine4heroes::FontSize::ADVENTURE_MESSAGE, engine4heroes::FontColor::GRAY };
        const std::vector<std::string> lines = wrapWords( text, font, display.width() - 8 );
        int32_t textWidth = 0;
        for ( const std::string & line : lines )
            textWidth = std::max( textWidth, engine4heroes::Text{ line, font }.width() );
        const int32_t width = textWidth + 8;
        const int32_t height = static_cast<int32_t>( lines.size() ) * lineHeight + 8;
        // Above the cursor, its bottom left corner at the hot spot; below it (20 px down) when there
        // is no room above; moved left to stay on the screen.
        int32_t x = mouseX;
        const int32_t y = mouseY < height ? mouseY + 20 : mouseY - height;
        if ( x + width > display.width() )
            x = display.width() - width;
        const engine4heroes::Rect box{ std::max( 0, x ), y, width, height };
        engine4heroes::Fill( display, box.x, box.y, box.width, box.height, 0xFF000000u );
        engine4heroes::Fill( display, box.x + 1, box.y + 1, box.width - 2, box.height - 2, 0xFFD8FFFFu ); // red in the low byte
        for ( size_t i = 0; i < lines.size(); ++i )
            engine4heroes::Text{ lines[i], font }.draw( box.x + 4, box.y + 4 + static_cast<int32_t>( i ) * lineHeight, textWidth, display );
        return box;
    }

    void previewStatDialog()
    {
        showMaterialsDialog( "Arena", "The instructor hands Aine an old, dented shield and nothing else.  An hour later, Aine is a bit battered and bruised, but she has learned a little something about defense.",
                             {}, {}, true, {}, false,
                             { { "melee_defense", 3, "Melee Defense" }, { "melee_attack", 3, "damage" }, { "speed", 1, "speed" }, { "experience", 1000, "experience" }, { "spell_points", 6, "spell points" } } );
    }

    void previewQuestionDialog()
    {
        showMaterialsDialog( "Gold Vein",
                             "This is a large deposit of gold, but without the proper equipment you will not be able to reap the benefits of these resources.  "
                             "For 15000 gold, 20 wood and 20 ore you could build a Gold Mine here.  Do you wish to build it now?",
                             {}, {}, true, {}, true );
    }

    int32_t showAdventureChoice( const std::string & message, const std::vector<AdventureChoice> & choices, const std::function<void()> & updateBackground )
    {
        return showChoiceDialog( message, choices, false, updateBackground );
    }

    void previewChoiceDialog( const bool interactive )
    {
        engine4heroes::drawMainMenuScreen();
        showChoiceDialog( "Just as you expected, the Treasure Chest is filled with gold.  Now, you must decide if you want to keep the gold or give it to "
                          "the local peasantry.",
                          { { ImageId::LAYERS_ICONS_MATERIALS_64, 3, "1500", "Keep the 1500 gold for yourself." },
                            { ImageId::LAYERS_ICONS_STATS_44, 2, "1000", "Donate the gold for 1000 experience." } },
                          !interactive, {} );
    }

    void previewMaterialsDialog()
    {
        engine4heroes::drawMainMenuScreen();
        showMaterialsDialog( "Campfire", "You were drawn to this Campfire by the smell of wood smoke, but you find the camp abandoned.  How odd!  You douse the flames, "
                             "search the supplies, and find 500 gold and 10 wood.",
                             { { 0, 500 }, { 1, 10 } }, {}, true, {} );
    }

    void previewArtifactDialog()
    {
        engine4heroes::drawMainMenuScreen();
        showMaterialsDialog( "Treasure Chest", "You smash open the Treasure Chest, but instead of a heap of gold you find " + artifactDisplayName( "artifacts.rings.Warlords Ring", true ) + ".", {},
                             { "artifacts.rings.Warlords Ring" }, true, {} );
    }

    void previewWagonDialog()
    {
        engine4heroes::drawMainMenuScreen();
        const std::vector<std::string> potions{ "artifacts.potions.Holy Water", "artifacts.potions.Potion of Healing", "artifacts.potions.Potion of Speed" };
        showMaterialsDialog( "Medicine Wagon",
                             "Judging by its dilapidated condition, this Medicine Wagon was abandoned long ago.  So, you help yourself to its contents, finding "
                                 + artifactDisplayName( potions[0] ) + ", " + artifactDisplayName( potions[1] ) + " and " + artifactDisplayName( potions[2] ) + ".",
                             {}, potions, true, {} );
    }

    bool confirmRestartGame( const std::function<void()> & updateBackground )
    {
        return showMessageDialog( "Are you sure you want to restart? Your current game will be lost.", true, false, true, updateBackground );
    }

    bool showGameSettingsDialog( const std::function<void()> & updateBackground )
    {
        return showOptionsDialog( false, updateBackground );
    }

    bool showCombatOptionsDialog( CombatOptions & options, const std::string & previewPath )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();
        auto & conf = Configuration::instance();
        engine4heroes::Image under;
        engine4heroes::Copy( display, under );

        // The layout (COMBAT.md 15b): the Background, and markers for everything else by their lower-cased names.
        const auto loadPieces = []( const std::string & resource ) {
            std::vector<std::pair<std::string, engine4heroes::Sprite>> pieces;
            const std::vector<uint8_t> data = Assets::getRawResource( resource );
            if ( data.empty() )
                return pieces;
            std::vector<std::string> names;
            std::vector<engine4heroes::Sprite> images = File::getImages( resource, data, &names );
            for ( size_t i = 0; i < images.size(); ++i ) {
                std::string name = i < names.size() ? names[i] : std::string();
                std::transform( name.begin(), name.end(), name.begin(), []( const unsigned char c ) { return static_cast<char>( std::tolower( c ) ); } );
                pieces.emplace_back( name, std::move( images[i] ) );
            }
            return pieces;
        };
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> layout = loadPieces( "layers.dialog.combat.options.h4d" );
        static const std::vector<std::pair<std::string, engine4heroes::Sprite>> largeButton = loadPieces( "layers.button.large.h4d" );
        const auto piece = []( const std::vector<std::pair<std::string, engine4heroes::Sprite>> & pieces, const std::string & name ) -> const engine4heroes::Sprite * {
            for ( const auto & [pieceName, sprite] : pieces )
                if ( pieceName == name )
                    return &sprite;
            return nullptr;
        };
        const engine4heroes::Sprite * background = piece( layout, "background" );
        if ( background == nullptr )
            return false;
        const int32_t dialogX = ( display.width() - background->width() ) / 2;
        const int32_t dialogY = ( display.height() - background->height() ) / 2;
        const auto area = [&]( const std::string & name ) -> engine4heroes::Rect {
            const engine4heroes::Sprite * marker = piece( layout, name );
            return marker == nullptr ? engine4heroes::Rect{ 0, 0, 0, 0 } : engine4heroes::Rect{ dialogX + marker->x(), dialogY + marker->y(), marker->width(), marker->height() };
        };
        // Text centred in a box, in the font heroes4.exe gives its height (FUN_00875BC0), black.
        const auto writeCentred = [&]( const std::string & text, const engine4heroes::Rect & box ) {
            if ( box.width <= 0 || text.empty() )
                return;
            const engine4heroes::Text line{ text, { engine4heroes::fontForBoxHeight( box.height ), engine4heroes::FontColor::GRAY } };
            line.draw( box.x + ( box.width - line.width() ) / 2, box.y + ( box.height - line.height() ) / 2, display );
        };
        const auto writeLeft = [&]( const std::string & text, const engine4heroes::Rect & box ) {
            if ( box.width <= 0 || text.empty() )
                return;
            const engine4heroes::Text line{ text, { engine4heroes::fontForBoxHeight( box.height ), engine4heroes::FontColor::GRAY } };
            line.draw( box.x, box.y + ( box.height - line.height() ) / 2, display );
        };

        CombatOptions state = options;
        int32_t soundVolume = conf.getSoundVolume();
        int32_t musicVolume = conf.getMusicVolume();
        int32_t combatSpeed = conf.getCombatSpeed();
        // The five checkboxes: marker, strings.text caption, value.
        struct Check
        {
            const char * marker;
            const char * caption;
            bool * value;
        };
        const std::array<Check, 5> checks{ { { "show_damage", "combat_options_show_damage_numbers.misc", &state.damageNumbers },
                                             { "show_death", "combat_options_show_death_numbers.misc", &state.deathNumbers },
                                             { "show_miscellaneous", "combat_options_show_other_numbers.misc", &state.otherNumbers },
                                             { "show_movement_grid", "combat_options_show_movement_shading.misc", &state.movementShadow },
                                             { "show_grid", "combat_options_show_combat_grid.misc", &state.grid } } };
        // The three sliders (t_scrollbar art, 203 px, centred on their markers as the adventure Options draw theirs).
        struct Slide
        {
            const char * marker;
            const char * label;
            const char * caption;
            int32_t * value;
            int32_t minimum;
            int32_t maximum;
        };
        const std::array<Slide, 3> slides{ { { "sound_volume", "sound_text", "sound.dialog", &soundVolume, 0, 100 },
                                             { "music_volume", "music_text", "music.dialog", &musicVolume, 0, 100 },
                                             { "combat_animation_speed", "combat_speed_text", "combat.dialog", &combatSpeed, -2, 6 } } };
        std::array<Game::ScrollInput, 3> scrolls;
        const auto sliderAt = [&]( const Slide & slide ) {
            const engine4heroes::Rect r = area( slide.marker );
            return engine4heroes::Rect{ r.x + ( r.width - 203 ) / 2, r.y + ( r.height - 41 ) / 2 + 4, 203, 41 };
        };
        // New, Load, Save, Quit: large text buttons (layers.button.large) with combat_options_*.misc captions; 🟡 shown
        // disabled until saving and leaving a battle exist.
        const std::array<std::pair<const char *, const char *>, 4> gameButtons{ { { "new_game_button", "combat_options_new.misc" },
                                                                                   { "load_game_button", "combat_options_load.misc" },
                                                                                   { "save_game_button", "combat_options_save.misc" },
                                                                                   { "quit_game_button", "combat_options_quit.misc" } } };
        engine4heroes::Button cancelButton{ ImageId::LAYERS_BUTTON_CANCEL, 3, 2 };
        engine4heroes::Button okayButton{ ImageId::LAYERS_BUTTON_OK, 3, 2 };
        cancelButton.setPosition( area( "cancel_button" ).x, area( "cancel_button" ).y );
        okayButton.setPosition( area( "ok_button" ).x, area( "ok_button" ).y );

        const auto redraw = [&]() {
            engine4heroes::Copy( under, display );
            engine4heroes::Blit( *background, display, dialogX + background->x(), dialogY + background->y() );
            writeCentred( Town::stringsText( "combat_options_title.misc" ), area( "title" ) );
            for ( const Check & check : checks ) {
                const engine4heroes::Rect box = area( std::string( check.marker ) + "_checkbox" );
                drawCheckbox( *check.value, events.isMouseCursorPosInArea( box ), box.x, box.y, display );
                writeLeft( Town::stringsText( check.caption ), area( std::string( check.marker ) + "_text" ) );
            }
            for ( size_t i = 0; i < slides.size(); ++i ) {
                const Slide & slide = slides[i];
                writeCentred( Town::stringsText( slide.caption ), area( slide.label ) );
                const engine4heroes::Rect r = sliderAt( slide );
                const int32_t value = *slide.value;
                const int32_t left = value <= slide.minimum ? 5 : scrolls[i].pressedArrow( events ) < 0 ? 6 : 7;
                const int32_t right = value >= slide.maximum ? 1 : scrolls[i].pressedArrow( events ) > 0 ? 2 : 3;
                drawSlider( value, slide.minimum, slide.maximum, left, right, r.x, r.y, display );
            }
            for ( const auto & [marker, caption] : gameButtons ) {
                const engine4heroes::Rect r = area( marker );
                if ( const engine4heroes::Sprite * look = piece( largeButton, "disabled" ) )
                    engine4heroes::Blit( *look, display, r.x, r.y );
                if ( const engine4heroes::Sprite * text = piece( largeButton, "disabled_text" ) )
                    writeCentred( Town::stringsText( caption ), { r.x + text->x(), r.y + text->y(), text->width(), text->height() } );
            }
            cancelButton.draw( display );
            okayButton.draw( display );
            display.render();
        };
        redraw();
        if ( !previewPath.empty() ) {
            engine4heroes::save( display, previewPath );
            engine4heroes::Copy( under, display );
            return false;
        }
        bool mouseWasDown = false;
        while ( events.HandleEvents( true, true ) ) {
            bool changed = events.hasMouseMoved();
            const bool mouseDown = events.isMouseLeftButtonPressed();
            changed = changed || mouseDown != mouseWasDown;
            if ( mouseDown && !mouseWasDown
                 && ( events.isMouseCursorPosInArea( cancelButton.area() ) || events.isMouseCursorPosInArea( okayButton.area() )
                      || std::any_of( checks.begin(), checks.end(), [&]( const Check & c ) { return events.isMouseCursorPosInArea( area( std::string( c.marker ) + "_checkbox" ) ); } ) ) )
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
            mouseWasDown = mouseDown;
            for ( const Check & check : checks )
                if ( events.MouseClickLeft( area( std::string( check.marker ) + "_checkbox" ) ) || events.MouseClickLeft( area( std::string( check.marker ) + "_text" ) ) ) {
                    *check.value = !*check.value;
                    changed = true;
                }
            for ( size_t i = 0; i < slides.size(); ++i ) {
                const Slide & slide = slides[i];
                const engine4heroes::Rect r = sliderAt( slide );
                Game::ScrollInput & scroll = scrolls[i];
                scroll.setGeometry( { r.x, r.y, 52, r.height }, { r.x + 147, r.y, 56, r.height }, { r.x + 52, r.y, 95, r.height }, 28, false );
                scroll.setRange( slide.minimum, slide.maximum );
                scroll.setValue( *slide.value );
                if ( scroll.handle( events, &changed ) ) {
                    *slide.value = scroll.value();
                    changed = true;
                }
            }
            // The volumes are heard while they move; Cancel puts them back.
            Mixer::setVolume( soundVolume );
            Music::setVolume( musicVolume );
            changed = cancelButton.setReleaseIndex( events.isMouseCursorPosInArea( cancelButton.area() ) ? 1 : 3 ) | changed;
            changed = okayButton.setReleaseIndex( events.isMouseCursorPosInArea( okayButton.area() ) ? 1 : 3 ) | changed;
            if ( changed )
                redraw();
            cancelButton.drawOnState( events.isMouseLeftButtonPressedAndHeldInArea( cancelButton.area() ) );
            okayButton.drawOnState( events.isMouseLeftButtonPressedAndHeldInArea( okayButton.area() ) );
            if ( events.MouseClickLeft( cancelButton.area() ) || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                Mixer::setVolume( conf.getSoundVolume() );
                Music::setVolume( conf.getMusicVolume() );
                engine4heroes::Copy( under, display );
                display.render();
                return false;
            }
            if ( events.MouseClickLeft( okayButton.area() ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) {
                conf.setSoundVolume( soundVolume );
                conf.setMusicVolume( musicVolume );
                conf.setCombatSpeed( combatSpeed );
                conf.save();
                options = state;
                engine4heroes::Copy( under, display );
                display.render();
                return true;
            }
        }
        return false;
    }

    bool confirmQuitFromAdventureMap( const std::function<void()> & updateBackground )
    {
        auto & display = engine4heroes::Display::instance();
        auto & events = LocalEvent::Get();

        engine4heroes::Image snapshot;
        engine4heroes::Copy( display, snapshot );

        constexpr int32_t dialogWidth = 560;
        constexpr int32_t dialogHeight = 140;
        constexpr int32_t buttonWidth = 166;
        constexpr int32_t buttonHeight = 40;
        int32_t dialogX = ( display.width() - dialogWidth ) / 2;
        int32_t dialogY = ( display.height() - dialogHeight ) / 2;
        bool dragging = false;
        engine4heroes::Point dragOffset;
        auto nextBackgroundFrame = std::chrono::steady_clock::now();
        const auto refreshBackground = [&]() {
            if ( !updateBackground || std::chrono::steady_clock::now() < nextBackgroundFrame )
                return;
            engine4heroes::Copy( snapshot, display );
            updateBackground();
            engine4heroes::Copy( display, snapshot );
            nextBackgroundFrame = std::chrono::steady_clock::now() + std::chrono::milliseconds( 16 );
        };

        const auto buttonArea = [&]( const int32_t index ) {
            constexpr int32_t gap = ( dialogWidth - 3 * buttonWidth ) / 4;
            return engine4heroes::Rect{ dialogX + gap + index * ( buttonWidth + gap ), dialogY + 75, buttonWidth, buttonHeight };
        };
        const auto redraw = [&]() {
            engine4heroes::Copy( snapshot, display );
            drawGenericDialog( dialogX, dialogY, dialogWidth, dialogHeight, display );

            const auto & titleParchment = Assets::getImage( ImageId::LAYERS_DIALOG_TITLE_SCROLL, 0 );
            const int32_t titleX = dialogX + ( dialogWidth - titleParchment.width() ) / 2;
            const int32_t titleY = dialogY + 8;
            engine4heroes::Blit( titleParchment, display, titleX, titleY );

            const engine4heroes::Text title{ "Quit", { engine4heroes::FontSize::LARGE, engine4heroes::FontColor::GRAY } };
            title.draw( titleX, titleY + 17, titleParchment.width(), display );

            constexpr std::array<const char *, 3> labels{ "Quit", "Save", "Cancel" };
            for ( int32_t i = 0; i < 3; ++i ) {
                const engine4heroes::Rect area = buttonArea( i );
                const bool enabled = i != 1; // Save-game support will be added separately.
                const bool pressed = enabled && events.isMouseLeftButtonPressedAndHeldInArea( area );
                engine4heroes::Blit( Assets::getImage( ImageId::LAYERS_LARGE_BUTTON, enabled ? ( pressed ? 2 : 4 ) : 0 ), display, area.x, area.y );
                const engine4heroes::Text label{ labels[static_cast<size_t>( i )],
                                                 { engine4heroes::FontSize::SMALL, engine4heroes::FontColor::GRAY } };
                label.draw( area.x + ( pressed ? 2 : 0 ), area.y + 11 + ( pressed ? 2 : 0 ), area.width, display );
            }
            display.render();
        };

        redraw();
        while ( events.HandleEvents( true, true ) ) {
            refreshBackground();
            const engine4heroes::Rect dragArea{ dialogX + 8, dialogY + 8, dialogWidth - 16, 55 };
            if ( !dragging && events.isMouseLeftButtonPressedInArea( dragArea ) ) {
                dragging = true;
                dragOffset = events.getMouseCursorPos() - engine4heroes::Point{ dialogX, dialogY };
            }
            if ( dragging && events.hasMouseMoved() ) {
                const engine4heroes::Point mouse = events.getMouseCursorPos();
                dialogX = std::clamp( mouse.x - dragOffset.x, 0, display.width() - dialogWidth );
                dialogY = std::clamp( mouse.y - dragOffset.y, 0, display.height() - dialogHeight );
            }
            if ( events.isMouseLeftButtonReleased() )
                dragging = false;

            if ( events.MouseClickLeft( buttonArea( 0 ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ENTER ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                return true;
            }
            if ( events.MouseClickLeft( buttonArea( 2 ) ) || events.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                engine4heroes::Copy( snapshot, display );
                display.render();
                return false;
            }

            redraw();
        }
        return true;
    }

    void previewScenarioDialog()
    {
        engine4heroes::drawMainMenuScreen();
        (void)showScenarioDialog( true );
    }

    void previewScenarioSetupDialog( const std::string & h4cPath )
    {
        engine4heroes::drawMainMenuScreen();
        (void)showScenarioSetupDialog( readScenarioInfo( h4cPath ), true );
    }
    void previewLoadGameDialog()
    {
        engine4heroes::drawMainMenuScreen();
        (void)showSavedGameDialog( SavedGameDialogMode::Load, nullptr, true );
    }
    void previewSaveGameDialog()
    {
        engine4heroes::drawMainMenuScreen();
        const GameSave::State previewState{ 1, 0, "preview", {} };
        (void)showSavedGameDialog( SavedGameDialogMode::Save, &previewState, true );
    }
    void previewOptionsScrollMenu()
    {
        engine4heroes::drawMainMenuScreen();
        engine4heroes::Button optionsButton{ getGameResourceId(), 17, 16 };
        showOptionsScrollMenu( optionsButton.area(), true );
    }

    void previewOptionsDialog()
    {
        engine4heroes::drawMainMenuScreen();
        showOptionsDialog( true );
    }

    void previewQuitDialog()
    {
        engine4heroes::drawMainMenuScreen();
        showMessageDialog( "Do you really want to quit?", true, true );
    }
    void previewInformationMessage( const std::string & text )
    {
        engine4heroes::drawMainMenuScreen();
        showMaterialsDialog( {}, text, {}, {}, true, {} );
    }
    void openMainMenu()
    {
        engine4heroes::drawMainMenuScreen();

        auto & display = engine4heroes::Display::instance();

        engine4heroes::Image background;
        engine4heroes::Copy( display, background );

        const int32_t resourceId{ getGameResourceId() };

        engine4heroes::Button newGameButton{ resourceId, 13, 12 };
        engine4heroes::Button loadGameButton{ resourceId, 5, 4 };
        engine4heroes::Button optionsButton{ resourceId, 17, 16 };
        engine4heroes::Button multiplayerButton{ resourceId, 9, 8 };
        engine4heroes::Button quitButton{ resourceId, 21, 20 };

        const engine4heroes::Rect loadGameTextArea{ getImageRect( Assets::getImage( resourceId, 6 ) ) };
        const engine4heroes::Rect networkTextArea{ getImageRect( Assets::getImage( resourceId, 10 ) ) };
        const engine4heroes::Rect newGameTextArea{ getImageRect( Assets::getImage( resourceId, 14 ) ) };
        const engine4heroes::Rect optionsTextArea{ getImageRect( Assets::getImage( resourceId, 18 ) ) };
        const engine4heroes::Rect quitTextArea{ getImageRect( Assets::getImage( resourceId, 22 ) ) };

        BackgroundButtonUpdater loadGameUpdater( background, loadGameTextArea, "Load Game" );
        BackgroundButtonUpdater networkUpdater( background, networkTextArea, "Multiplayer" );
        BackgroundButtonUpdater newGameUpdater( background, newGameTextArea, "New Game" );
        BackgroundButtonUpdater optionsUpdater( background, optionsTextArea, "Options" );
        BackgroundButtonUpdater quitUpdater( background, quitTextArea, "Quit" );

        newGameButton.subscribe( &newGameUpdater );
        loadGameButton.subscribe( &loadGameUpdater );
        optionsButton.subscribe( &optionsUpdater );
        multiplayerButton.subscribe( &networkUpdater );
        quitButton.subscribe( &quitUpdater );

        newGameButton.draw();
        loadGameButton.draw();
        optionsButton.draw();
        multiplayerButton.draw();
        quitButton.draw();

        display.render();

        AudioManager::PlayMusicAsync( AudioId::MAIN_MENU, Music::PlaybackMode::REWIND_AND_PLAY_INFINITE );

        auto & eventHandler = LocalEvent::Get();
        while ( eventHandler.HandleEvents( true, true ) ) {
            updateReleaseIndex( eventHandler, newGameButton, background, display );
            updateReleaseIndex( eventHandler, loadGameButton, background, display );
            updateReleaseIndex( eventHandler, optionsButton, background, display );
            updateReleaseIndex( eventHandler, multiplayerButton, background, display );
            updateReleaseIndex( eventHandler, quitButton, background, display );

            newGameButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( newGameButton.area() ) );
            loadGameButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( loadGameButton.area() ) );
            optionsButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( optionsButton.area() ) );
            multiplayerButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( multiplayerButton.area() ) );
            quitButton.drawOnState( eventHandler.isMouseLeftButtonPressedAndHeldInArea( quitButton.area() ) );

            if ( eventHandler.MouseClickLeft( newGameButton.area() ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                const int32_t selection = showNewGameScrollMenu( newGameButton.area() );
                if ( selection == 0 ) {
                    if ( showScenarioDialog() )
                        return;
                }
                else if ( selection >= 0 )
                    showMessageDialog( "Work in progress", false );
            }
            else if ( eventHandler.MouseClickLeft( loadGameButton.area() ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                GameSave::State loaded;
                if ( Game::chooseGameToLoad( loaded ) ) {
                    if ( !Game::isWholeGameSave( loaded.payload ) )
                        Game::reportUnreadableSave( loaded );
                    else {
                        // SAVE_PLAN S1: the loaded game; the menu is built again when it ends (or the program ends with it).
                        bool quit = false;
                        try {
                            quit = Game::resumeAdventureMap( loaded.payload ) == Game::AdventureMapResult::Quit;
                        }
                        catch ( const std::exception & ex ) {
                            showMessageDialog( std::string( "Unable to load this game: " ) + ex.what(), false );
                        }
                        if ( quit )
                            return;
                        openMainMenu();
                        return;
                    }
                }
            }
            else if ( eventHandler.MouseClickLeft( optionsButton.area() ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                const int32_t selection = showOptionsScrollMenu( optionsButton.area() );
                if ( selection == 0 && showOptionsDialog() ) {
                    // Rebuild the menu for the newly allocated display surface.
                    openMainMenu();
                    return;
                }
                else if ( selection == 1 ) {
                    // D8d (UI.md "The high scores"): the main menu's High Scores (FUN_00773FC0 -> t_high_score_dialog).
                    HighScores::Tables tables = HighScores::load();
                    Game::showHighScoreDialog( tables, false );
                }
                else if ( selection > 0 )
                    showMessageDialog( "Work in progress", false );
            }
            else if ( eventHandler.MouseClickLeft( multiplayerButton.area() ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                showMessageDialog( "Work in progress", false );
            }
            else if ( eventHandler.MouseClickLeft( quitButton.area() ) ) {
                AudioManager::PlaySound( AudioId::MISCELLANEOUS_BUTTON );
                if ( showMessageDialog( "Do you really want to quit?", true ) ) {
                    // Leave normally so main() destroys audio, rendering and SDL.
                    return;
                }
            }
            else if ( eventHandler.isKeyPressed( engine4heroes::Key::KEY_ESCAPE ) ) {
                if ( showMessageDialog( "Do you really want to quit?", true ) )
                    return;
            }
        }
    }
}

namespace Game
{
    ScenarioTexts scenarioTexts( const std::string & h4cPath )
    {
        const ScenarioInfo info = readScenarioInfo( std::filesystem::path( h4cPath ) );
        ScenarioTexts texts;
        texts.name = info.title;
        texts.description = info.description;
        texts.difficulty = info.difficulty <= 4 ? info.difficulty : 1;
        texts.victory = !info.victoryCondition.empty() ? info.victoryCondition : Town::stringsText( "default_victory_condition" );
        texts.loss = !info.lossCondition.empty() ? info.lossCondition : Town::stringsText( "default_loss_condition" );
        return texts;
    }
}
