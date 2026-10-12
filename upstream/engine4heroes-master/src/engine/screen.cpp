/***************************************************************************
 *   engine4heroes: https://github.com/ihhub/engine4heroes                 *
 *   Copyright (C) 2026                                                    *
 *                                                                         *
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2020 - 2025                                             *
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

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <ostream>
#include <set>
#include <utility>

// Managing compiler warnings for SDL headers
#if defined( __GNUC__ )
#pragma GCC diagnostic push

#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wswitch-default"
#endif

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_version.h>
#include <SDL3/SDL_video.h>

// Managing compiler warnings for SDL headers
#if defined( __GNUC__ )
#pragma GCC diagnostic pop
#endif

#include "logging.h"
#include "math_tools.h"
#include "screen.h"
#include "system.h"

namespace
{
    // Returns nearest screen supported resolution
    engine4heroes::ResolutionInfo GetNearestResolution( engine4heroes::ResolutionInfo resolutionInfo, const std::vector<engine4heroes::ResolutionInfo> & resolutions )
    {
        if ( resolutions.empty() ) {
            return resolutionInfo;
        }

        if ( resolutionInfo.gameWidth < 1 ) {
            resolutionInfo.gameWidth = 1;
        }

        if ( resolutionInfo.gameHeight < 1 ) {
            resolutionInfo.gameHeight = 1;
        }

        if ( resolutionInfo.screenWidth < resolutionInfo.gameWidth ) {
            resolutionInfo.screenWidth = resolutionInfo.gameWidth;
        }

        if ( resolutionInfo.screenHeight < resolutionInfo.gameHeight ) {
            resolutionInfo.screenHeight = resolutionInfo.gameHeight;
        }

        const double gameX = resolutionInfo.gameWidth;
        const double gameY = resolutionInfo.gameHeight;
        const double screenX = resolutionInfo.screenWidth;
        const double screenY = resolutionInfo.screenHeight;

        std::vector<double> similarity( resolutions.size(), 0 );
        for ( size_t i = 0; i < resolutions.size(); ++i ) {
            similarity[i] = std::fabs( resolutions[i].gameWidth - gameX ) / gameX + std::fabs( resolutions[i].gameHeight - gameY ) / gameY
                            + std::fabs( resolutions[i].screenWidth - screenX ) / screenX + std::fabs( resolutions[i].screenHeight - screenY ) / screenY;
        }

        const std::vector<double>::difference_type id = std::distance( similarity.begin(), std::min_element( similarity.begin(), similarity.end() ) );

        return resolutions[id];
    }

    bool IsLowerThanDefaultRes( const engine4heroes::ResolutionInfo & value )
    {
        return value.gameWidth < engine4heroes::Display::DEFAULT_WIDTH || value.gameHeight < engine4heroes::Display::DEFAULT_HEIGHT;
    }

    std::set<engine4heroes::ResolutionInfo> FilterResolutions( const std::set<engine4heroes::ResolutionInfo> & resolutionSet )
    {
        static_assert( engine4heroes::Display::DEFAULT_WIDTH == 800 && engine4heroes::Display::DEFAULT_HEIGHT == 600, "Default resolution must be 640 x 480" );

        if ( resolutionSet.empty() ) {
            return { { engine4heroes::Display::DEFAULT_WIDTH, engine4heroes::Display::DEFAULT_HEIGHT } };
        }

        std::set<engine4heroes::ResolutionInfo> resolutions;

        for ( const engine4heroes::ResolutionInfo & resolution : resolutionSet ) {
            if ( IsLowerThanDefaultRes( resolution ) ) {
                continue;
            }

            resolutions.emplace( resolution );
        }

        if ( resolutions.empty() ) {
            return { { engine4heroes::Display::DEFAULT_WIDTH, engine4heroes::Display::DEFAULT_HEIGHT } };
        }

        {
            // TODO: add resolutions which are close to the current screen aspect ratio.
            // Some operating systems do not work well with SDL so they return very limited number of high resolutions.
            // Populate missing resolutions into the list.
            const std::set<engine4heroes::ResolutionInfo> possibleResolutions
                = { { 800, 600 },   { 1024, 768 }, { 1152, 864 },  { 1280, 600 }, { 1280, 720 }, { 1280, 768 },  { 1280, 960 },
                    { 1280, 1024 }, { 1360, 768 }, { 1400, 1050 }, { 1440, 900 }, { 1600, 900 }, { 1680, 1050 }, { 1920, 1080 } };

            assert( !resolutions.empty() );
            const engine4heroes::ResolutionInfo lowestResolution = *( resolutions.begin() );

            for ( const engine4heroes::ResolutionInfo & resolution : possibleResolutions ) {
                if ( lowestResolution.gameWidth < resolution.gameWidth || lowestResolution.gameHeight < resolution.gameHeight || lowestResolution == resolution ) {
                    continue;
                }

                resolutions.emplace( resolution );
            }
        }

        std::set<engine4heroes::ResolutionInfo> scaledResolutions;

        {
            // Widescreen devices support much higher resolutions but items on such resolutions are too tiny. In order to improve user
            // experience on these devices we are adding a special non-standard resolution with (potentially) non-integer scale.
            assert( !resolutions.empty() );
            const engine4heroes::ResolutionInfo biggestResolution = *( std::prev( resolutions.end() ) );
            assert( biggestResolution.gameWidth == biggestResolution.screenWidth && biggestResolution.gameHeight == biggestResolution.screenHeight );

            // This resolution should be really "widescreen" (or at least square), i.e. the width should be not less than the height, otherwise
            // the scaled resolution's in-game width will become less than DEFAULT_WIDTH
            if ( biggestResolution.gameWidth > engine4heroes::Display::DEFAULT_WIDTH && biggestResolution.gameWidth >= biggestResolution.gameHeight ) {
                assert( biggestResolution.gameHeight >= engine4heroes::Display::DEFAULT_HEIGHT );

                scaledResolutions.emplace( biggestResolution.gameWidth * engine4heroes::Display::DEFAULT_HEIGHT / biggestResolution.gameHeight,
                                           engine4heroes::Display::DEFAULT_HEIGHT, biggestResolution.gameWidth, biggestResolution.gameHeight );
            }
        }

        // Try to find and add scaled resolutions with integer scale (x2, x3, x4, etc) which correspond to existing "hardware" resolutions
        for ( const engine4heroes::ResolutionInfo & resolution : resolutions ) {
            assert( resolution.gameWidth == resolution.screenWidth && resolution.gameHeight == resolution.screenHeight );

            const int32_t maxScale
                = std::min( resolution.gameWidth / engine4heroes::Display::DEFAULT_WIDTH, resolution.gameHeight / engine4heroes::Display::DEFAULT_HEIGHT );

            for ( int32_t scale = 2; scale <= maxScale; ++scale ) {
                if ( resolution.gameWidth % scale != 0 || resolution.gameHeight % scale != 0 ) {
                    continue;
                }

                scaledResolutions.emplace( resolution.gameWidth / scale, resolution.gameHeight / scale, resolution.gameWidth, resolution.gameHeight );
            }
        }

        resolutions.merge( scaledResolutions );

        return resolutions;
    }

    // Updates `roi` to be only inside {0, 0, width, height} rectangle.
    // Returns false if `roi` is out of such rectangle.
    bool getActiveArea( engine4heroes::Rect & roi, const int32_t width, const int32_t height )
    {
        if ( roi.width <= 0 || roi.height <= 0 || roi.x >= width || roi.y >= height ) {
            return false;
        }

        if ( roi.x < 0 ) {
            if ( -roi.x >= roi.width ) {
                return false;
            }

            roi.width += roi.x;
            roi.x = 0;
        }

        if ( roi.y < 0 ) {
            if ( -roi.y >= roi.height ) {
                return false;
            }

            roi.height += roi.y;
            roi.y = 0;
        }

        if ( const int32_t offsetX = roi.x + roi.width - width; offsetX > 0 ) {
            if ( offsetX >= roi.width ) {
                return false;
            }

            roi.width -= offsetX;
        }

        if ( const int32_t offsetY = roi.y + roi.height - height; offsetY > 0 ) {
            if ( offsetY >= roi.height ) {
                return false;
            }

            roi.height -= offsetY;
        }

        return true;
    }

    class BaseSDLRenderer
    {
    protected:
        std::vector<uint32_t> _palette32Bit;
        std::vector<SDL_Color> _palette8Bit;

        static void copyImageToSurface( const engine4heroes::Image & image, SDL_Surface * surface, const engine4heroes::Rect & roi )
        {
            assert( surface != nullptr && !image.empty() );

            if ( SDL_BYTESPERPIXEL( surface->format ) != 4 ) {
                assert( 0 );
                return;
            }

            if ( SDL_MUSTLOCK( surface ) ) {
                if ( !SDL_LockSurface( surface ) ) {
                    ERROR_LOG( "Failed to lock surface. The error description: " << SDL_GetError() )
                }
            }

            const int32_t imageWidth = image.width();
            const int32_t imageHeight = image.height();

            const bool fullFrame = ( roi.width == imageWidth ) && ( roi.height == imageHeight );

            const uint32_t * imageIn = image.image();

            if ( fullFrame ) {
                uint32_t * out = static_cast<uint32_t *>( surface->pixels );

                memcpy( out, imageIn, imageWidth * imageHeight * sizeof( uint32_t ) );
            }
            else {
                uint32_t * outY = static_cast<uint32_t *>( surface->pixels );
                const uint32_t * outYEnd = outY + imageWidth * roi.height;
                const uint32_t * inY = imageIn + roi.x + roi.y * imageWidth;

                for ( ; outY != outYEnd; outY += imageWidth, inY += imageWidth ) {
                    memcpy( outY, inY, roi.width * sizeof( uint32_t ) );
                }
            }

            if ( SDL_MUSTLOCK( surface ) ) {
                SDL_UnlockSurface( surface );
            }
        }

        static SDL_Surface * generateIconSurface( const engine4heroes::Image & icon )
        {
            if ( icon.empty() ) {
                // What are you trying to do? Icon should have not empty both image and transform layers.
                assert( 0 );
                return nullptr;
            }

            SDL_Surface * surface = SDL_CreateSurface( icon.width(), icon.height(), SDL_PIXELFORMAT_RGBA32 );
            if ( surface == nullptr ) {
                ERROR_LOG( "Failed to create a surface of " << icon.width() << " x " << icon.height() << " size for cursor. The error: " << SDL_GetError() )
                return nullptr;
            }

            const uint32_t width = icon.width();
            const uint32_t height = icon.height();

            uint32_t * out = static_cast<uint32_t *>( surface->pixels );
            const uint32_t * in = icon.image();
            memcpy( out, in, width * height * sizeof( uint32_t ) );

            return surface;
        }
    };

    void setSystemCursorVisible( const bool show )
    {
        if ( !( show ? SDL_ShowCursor() : SDL_HideCursor() ) ) {
            ERROR_LOG( "Failed to " << ( show ? "show" : "hide" ) << " the system cursor. The error description: " << SDL_GetError() )
        }
    }

    class RenderCursor final : public engine4heroes::Cursor
    {
    public:
        RenderCursor( const RenderCursor & ) = delete;

        ~RenderCursor() override
        {
            clear();
        }

        RenderCursor & operator=( const RenderCursor & ) = delete;

        void show( const bool enable ) override
        {
            engine4heroes::Cursor::show( enable );

            if ( !_emulation ) {
                setSystemCursorVisible( _show );
            }
        }

        bool isVisible() const override
        {
            if ( _emulation ) {
                return engine4heroes::Cursor::isVisible();
            }

            return engine4heroes::Cursor::isVisible() && SDL_CursorVisible();
        }

        void update( const engine4heroes::Image & image, int32_t offsetX, int32_t offsetY ) override
        {
            if ( image.empty() ) {
                // What are you trying to do? Set an invisible cursor? Use hide() method!
                assert( 0 );
                return;
            }

            if ( _emulation ) {
                engine4heroes::Cursor::update( image, offsetX, offsetY );
                return;
            }

            SDL_Surface * surface = SDL_CreateSurface( image.width(), image.height(), SDL_PIXELFORMAT_RGBA32 );
            if ( surface == nullptr ) {
                ERROR_LOG( "Failed to create a surface of " << image.width() << " x " << image.height() << " size for cursor. The error: " << SDL_GetError() )
                return;
            }

            const uint32_t width = image.width();
            const uint32_t height = image.height();

            uint32_t * out = static_cast<uint32_t *>( surface->pixels );
            const uint32_t * in = image.image();
            memcpy( out, in, width * height * sizeof( uint32_t ) );

            SDL_Cursor * tempCursor = SDL_CreateColorCursor( surface, offsetX, offsetY );
            if ( tempCursor == nullptr ) {
                ERROR_LOG( "Failed to create a cursor. The error description: " << SDL_GetError() )
            }
            else {
                SDL_SetCursor( tempCursor );
            }

            setSystemCursorVisible( _show );
            SDL_DestroySurface( surface );

            if ( tempCursor != nullptr ) {
                clear();
                std::swap( _cursor, tempCursor );
            }
        }

        void enableSoftwareEmulation( const bool enable ) override
        {
            if ( enable == _emulation ) {
                return;
            }

            if ( enable ) {
                clear();

                setSystemCursorVisible( false );

                _emulation = true;
            }
            else {
                setSystemCursorVisible( _show );

                _emulation = false;
            }

            if ( _cursorUpdater != nullptr ) {
                _cursorUpdater();
            }
        }

        static RenderCursor * create()
        {
            return new RenderCursor;
        }

    private:
        SDL_Cursor * _cursor{ nullptr };

        RenderCursor()
        {
            _emulation = false;

            setSystemCursorVisible( _show );
        }

        void clear()
        {
            if ( _cursor != nullptr ) {
                SDL_DestroyCursor( _cursor );
                _cursor = nullptr;
            }
        }
    };

    bool shouldUseFullscreenDesktopMode()
    {
        return engine4heroes::cursor().isSoftwareEmulation();
    }

    std::vector<SDL_DisplayID> getDisplays()
    {
        int displayCount = 0;
        SDL_DisplayID * displays = SDL_GetDisplays( &displayCount );
        if ( displays == nullptr ) {
            ERROR_LOG( "Failed to get the list of displays. The error description: " << SDL_GetError() )
            return {};
        }

        std::vector<SDL_DisplayID> result( displays, displays + displayCount );
        SDL_free( displays );
        return result;
    }

    std::optional<bool> isWindowInAnyDisplay( const engine4heroes::ResolutionInfo & resolutionInfo, const engine4heroes::Point & windowPos )
    {
        const std::vector<SDL_DisplayID> displays = getDisplays();
        if ( displays.empty() ) {
            return std::nullopt;
        }

        for ( const SDL_DisplayID displayId : displays ) {
            SDL_Rect displayBounds;
            if ( !SDL_GetDisplayBounds( displayId, &displayBounds ) ) {
                ERROR_LOG( "Failed to get display bounds for display #" << displayId << ". The error: " << SDL_GetError() )
                continue;
            }
            const int displayMaxX = displayBounds.x + displayBounds.w;
            const int displayMaxY = displayBounds.y + displayBounds.h;
            const int32_t windowMaxX = windowPos.x + resolutionInfo.screenWidth;
            const int32_t windowMaxY = windowPos.y + resolutionInfo.screenHeight;
            if ( windowPos.x >= displayBounds.x && windowMaxX < displayMaxX && windowPos.y >= displayBounds.y && windowMaxY < displayMaxY ) {
                return true;
            }
        }
        return false;
    }

    class RenderEngine final : public engine4heroes::BaseRenderEngine, public BaseSDLRenderer
    {
    public:
        RenderEngine( const RenderEngine & ) = delete;

        ~RenderEngine() override
        {
            clear();
        }

        RenderEngine & operator=( const RenderEngine & ) = delete;

        void toggleFullScreen() override
        {
            if ( _window == nullptr ) {
                BaseRenderEngine::toggleFullScreen();
                return;
            }

            const bool enableFullScreen = !isFullScreen();
            if ( enableFullScreen ) {
                // Update the window position, in case we get queried for it
                SDL_GetWindowPosition( _window, &_prevWindowPos.x, &_prevWindowPos.y );

                // If the window size has been manually changed to one that does not match any of the resolutions supported by the display, then after switching
                // to full-screen mode, the in-game display area may not occupy the entire screen, and black bars will remain on the sides of the screen. In this
                // case, even if an exclusive full-screen mode is requested, the desktop full-screen mode will still be used under the hood. To avoid
                // this, we need to remember the window size (to restore it later when turning off full-screen mode) and then set the window size to the size of
                // the in-game display area before switching to the full-screen mode.
                SDL_GetWindowSize( _window, &_windowedSize.width, &_windowedSize.height );

                if ( const engine4heroes::Display & display = engine4heroes::Display::instance(); display.width() != 0 && display.height() != 0 ) {
                    assert( display.screenSize().width >= display.width() && display.screenSize().height >= display.height() );

                    SDL_SetWindowSize( _window, display.screenSize().width, display.screenSize().height );
                }
            }

            _setFullScreen( enableFullScreen, engine4heroes::Display::instance().screenSize() );

            _syncFullScreen();

            // If the full-screen mode has been turned off, then restore the remembered window size.
            if ( !isFullScreen() && _windowedSize.width != 0 && _windowedSize.height != 0 ) {
                SDL_SetWindowSize( _window, _windowedSize.width, _windowedSize.height );
            }

            _retrieveWindowInfo();
            _toggleMouseCaptureMode();
        }

        bool isFullScreen() const override
        {
            if ( _window == nullptr ) {
                return BaseRenderEngine::isFullScreen();
            }

            return ( SDL_GetWindowFlags( _window ) & SDL_WINDOW_FULLSCREEN ) != 0;
        }

        std::vector<engine4heroes::ResolutionInfo> getAvailableResolutions() const override
        {
            std::set<engine4heroes::ResolutionInfo> resolutionSet;

            const std::vector<SDL_DisplayID> displays = getDisplays();
            for ( const SDL_DisplayID displayId : displays ) {
                int displayModeCount = 0;
                SDL_DisplayMode ** displayModes = SDL_GetFullscreenDisplayModes( displayId, &displayModeCount );
                if ( displayModes == nullptr ) {
                    ERROR_LOG( "Failed to get display modes for display " << displayId << ". The error description: " << SDL_GetError() )
                    continue;
                }

                for ( int i = 0; i < displayModeCount; ++i ) {
                    resolutionSet.emplace( displayModes[i]->w, displayModes[i]->h );
                }

                SDL_free( displayModes );
            }

            resolutionSet = FilterResolutions( resolutionSet );

            if ( displays.empty() ) {
                return std::vector<engine4heroes::ResolutionInfo>{ resolutionSet.rbegin(), resolutionSet.rend() };
            }

            if ( !shouldUseFullscreenDesktopMode() ) {
                // If software emulation is not enabled it means that we need to use resolutions supported
                // by the hardware.
                return std::vector<engine4heroes::ResolutionInfo>{ resolutionSet.rbegin(), resolutionSet.rend() };
            }

            // We should limit all available resolutions to the one which is currently chosen on the system
            // to avoid ending up having application window which is bigger than the screen resolution.
            SDL_DisplayMode maxDisplayMode{};

            for ( const SDL_DisplayID displayId : displays ) {
                const SDL_DisplayMode * displayMode = SDL_GetCurrentDisplayMode( displayId );
                if ( displayMode == nullptr ) {
                    ERROR_LOG( "Failed to retrieve the current display mode for display " << displayId << ". The error description: " << SDL_GetError() )
                    continue;
                }

                // There is no an ideal formula of how to choose the biggest resolution among multiple displays
                // so let's use a simple and well-known approach.
                maxDisplayMode.w = std::max( maxDisplayMode.w, displayMode->w );
                maxDisplayMode.h = std::max( maxDisplayMode.h, displayMode->h );
            }

            if ( maxDisplayMode.w == 0 || maxDisplayMode.h == 0 ) {
                // None of displays returned a value display mode.
                return std::vector<engine4heroes::ResolutionInfo>{ resolutionSet.rbegin(), resolutionSet.rend() };
            }

            // If the current display resolution is somehow very small, ignore it.
            // It could happen when a device has smaller than the required by the engine resolution.
            if ( maxDisplayMode.w < engine4heroes::Display::DEFAULT_WIDTH || maxDisplayMode.h < engine4heroes::Display::DEFAULT_HEIGHT ) {
                return std::vector<engine4heroes::ResolutionInfo>{ resolutionSet.rbegin(), resolutionSet.rend() };
            }

            std::vector<engine4heroes::ResolutionInfo> temp;
            for ( auto iter = resolutionSet.rbegin(); iter != resolutionSet.rend(); ++iter ) {
                if ( iter->screenWidth <= maxDisplayMode.w && iter->screenHeight <= maxDisplayMode.h ) {
                    temp.emplace_back( *iter );
                }
            }

            return temp;
        }

        void setTitle( const std::string & title ) override
        {
            if ( _window == nullptr ) {
                return;
            }

            SDL_SetWindowTitle( _window, System::encLocalToUTF8( title ).c_str() );
        }

        void setIcon( const engine4heroes::Image & icon ) override
        {
            if ( _window == nullptr )
                return;

            SDL_Surface * surface = generateIconSurface( icon );
            if ( surface == nullptr )
                return;

            SDL_SetWindowIcon( _window, surface );

            SDL_DestroySurface( surface );
        }

        engine4heroes::Rect getActiveWindowROI() const override
        {
            return _activeWindowROI;
        }

        engine4heroes::Size getCurrentScreenResolution() const override
        {
            return _currentScreenResolution;
        }

        static RenderEngine * create()
        {
            return new RenderEngine;
        }

        void setVSync( const bool enable ) override
        {
            _isVSyncEnabled = enable;

            if ( _renderer == nullptr ) {
                return;
            }

            _toggleVSync();
        }

        int32_t getRefreshRate() const override
        {
            if ( _window == nullptr ) {
                return 0;
            }
            const SDL_DisplayID displayId = SDL_GetDisplayForWindow( _window );
            const SDL_DisplayMode * mode = ( displayId == 0 ) ? nullptr : SDL_GetCurrentDisplayMode( displayId );
            if ( mode == nullptr ) {
                return 0;
            }
            return static_cast<int32_t>( std::lround( mode->refresh_rate ) );
        }

        engine4heroes::Point getWindowPos() const override
        {
            if ( isFullScreen() ) {
                return _prevWindowPos;
            }
            if ( _window == nullptr ) {
                return { -1, -1 };
            }
            engine4heroes::Point result;
            SDL_GetWindowPosition( _window, &result.x, &result.y );
            return result;
        }

        void setWindowPos( const engine4heroes::Point pos ) override
        {
            if ( pos == engine4heroes::Point{ -1, -1 } ) {
                _prevWindowPos = { SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED };
            }
            else {
                _prevWindowPos = pos;
            }
        }

    private:
        SDL_Window * _window{ nullptr };
        SDL_Surface * _surface{ nullptr };
        SDL_Renderer * _renderer{ nullptr };
        SDL_Texture * _texture{ nullptr };

        std::string _previousWindowTitle;
        engine4heroes::Point _prevWindowPos{ SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED };
        engine4heroes::Size _currentScreenResolution;
        engine4heroes::Rect _activeWindowROI;

        engine4heroes::Size _windowedSize;

        bool _isVSyncEnabled{ false };

        RenderEngine() = default;

        void clear() override
        {
            if ( _texture != nullptr ) {
                SDL_DestroyTexture( _texture );
                _texture = nullptr;
            }

            if ( _renderer != nullptr ) {
                SDL_DestroyRenderer( _renderer );
                _renderer = nullptr;
            }

            if ( _window != nullptr ) {
                // Let's collect needed info about previous setup
                if ( !isFullScreen() ) {
                    SDL_GetWindowPosition( _window, &_prevWindowPos.x, &_prevWindowPos.y );
                }
                _previousWindowTitle = System::encUTF8ToLocal( SDL_GetWindowTitle( _window ) );

                SDL_DestroyWindow( _window );
                _window = nullptr;
            }

            if ( _surface != nullptr ) {
                SDL_DestroySurface( _surface );
                _surface = nullptr;
            }

            _windowedSize = {};
        }

        void render( const engine4heroes::Image & display, const engine4heroes::Rect & roi ) override
        {
            if ( _surface == nullptr ) {
                return;
            }

            assert( _renderer != nullptr && _texture != nullptr );

            copyImageToSurface( display, _surface, roi );

            const bool fullFrame = ( roi.width == display.width() ) && ( roi.height == display.height() );
            if ( fullFrame ) {
                if ( !SDL_UpdateTexture( _texture, nullptr, _surface->pixels, _surface->pitch ) ) {
                    ERROR_LOG( "Failed to update texture. The error description: " << SDL_GetError() )
                }
            }
            else {
                SDL_Rect area;
                area.x = roi.x;
                area.y = roi.y;
                area.w = roi.width;
                area.h = roi.height;

                if ( !SDL_UpdateTexture( _texture, &area, _surface->pixels, _surface->pitch ) ) {
                    ERROR_LOG( "Failed to update texture. The error description: " << SDL_GetError() )
                }
            }

            if ( !SDL_RenderClear( _renderer ) ) {
                ERROR_LOG( "Failed to clear renderer. The error description: " << SDL_GetError() )
                return;
            }

            if ( !SDL_RenderTexture( _renderer, _texture, nullptr, nullptr ) ) {
                ERROR_LOG( "Failed to copy render. The error description: " << SDL_GetError() )
                return;
            }

            SDL_RenderPresent( _renderer );
        }

        bool allocate( engine4heroes::ResolutionInfo & resolutionInfo, bool isFullScreen ) override
        {
            clear();

            const std::vector<engine4heroes::ResolutionInfo> resolutions = getAvailableResolutions();
            assert( !resolutions.empty() );
            if ( !resolutions.empty() ) {
                // Display modes describe physical window sizes. Preserve the requested
                // logical game canvas so a high-DPI window does not turn into an
                // unsupported main-menu resource resolution.
                const int32_t gameWidth = resolutionInfo.gameWidth;
                const int32_t gameHeight = resolutionInfo.gameHeight;
                resolutionInfo = GetNearestResolution( resolutionInfo, resolutions );
                resolutionInfo.gameWidth = gameWidth;
                resolutionInfo.gameHeight = gameHeight;
            }

#if defined( ANDROID ) || defined( __IPHONEOS__ )
            // Same as ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
            if ( !SDL_SetHint( SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight" ) ) {
                ERROR_LOG( "Failed to set the " SDL_HINT_ORIENTATIONS " hint." )
            }
#endif

            std::optional<bool> isInDisplay = isWindowInAnyDisplay( resolutionInfo, _prevWindowPos );

            // check if the previous window position is within display or error occured
            if ( !isInDisplay || !*isInDisplay ) {
                // reset position if it is not within the bounds of any display
                _prevWindowPos = { SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED };
            }

            // Setting this hint prevents the window to regain focus after losing it in fullscreen mode.
            // It also fixes issues when SDL_UpdateTexture() calls fail because of refocusing.
            if ( !SDL_SetHint( SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0" ) ) {
                ERROR_LOG( "Failed to set the " SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS " hint." )
            }

            // The window is created hidden so that it is shown only once it has its final position and full-screen state.
            const SDL_PropertiesID windowProperties = SDL_CreateProperties();
            SDL_SetStringProperty( windowProperties, SDL_PROP_WINDOW_CREATE_TITLE_STRING, System::encLocalToUTF8( _previousWindowTitle ).c_str() );
            SDL_SetNumberProperty( windowProperties, SDL_PROP_WINDOW_CREATE_X_NUMBER, _prevWindowPos.x );
            SDL_SetNumberProperty( windowProperties, SDL_PROP_WINDOW_CREATE_Y_NUMBER, _prevWindowPos.y );
            SDL_SetNumberProperty( windowProperties, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, resolutionInfo.screenWidth );
            SDL_SetNumberProperty( windowProperties, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, resolutionInfo.screenHeight );
            // Not resizable: a window of another size than the game scales the picture and blurs it (keepWindowSharp).
            SDL_SetBooleanProperty( windowProperties, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, false );
            SDL_SetBooleanProperty( windowProperties, SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN, true );

            _window = SDL_CreateWindowWithProperties( windowProperties );
            SDL_DestroyProperties( windowProperties );

            if ( _window == nullptr ) {
                ERROR_LOG( "Failed to create an application window of " << resolutionInfo.screenWidth << " x " << resolutionInfo.screenHeight
                                                                        << " size. The error: " << SDL_GetError() )
                clear();
                return false;
            }

            if ( isFullScreen ) {
                _setFullScreen( true, { resolutionInfo.screenWidth, resolutionInfo.screenHeight } );
            }

            if ( !SDL_ShowWindow( _window ) ) {
                ERROR_LOG( "Failed to show the application window. The error: " << SDL_GetError() )
            }
            SDL_SyncWindow( _window );

            _syncFullScreen();

            // The surface has no alpha channel: memory byte order R,G,B,X.
            _surface = SDL_CreateSurface( resolutionInfo.gameWidth, resolutionInfo.gameHeight, SDL_PIXELFORMAT_XBGR8888 );
            if ( _surface == nullptr ) {
                ERROR_LOG( "Failed to create a surface of " << resolutionInfo.gameWidth << " x " << resolutionInfo.gameHeight << " size. The error: " << SDL_GetError() )
                clear();
                return false;
            }

            if ( _surface->w <= 0 || _surface->h <= 0 || _surface->w != resolutionInfo.gameWidth || _surface->h != resolutionInfo.gameHeight ) {
                clear();
                return false;
            }

            // Let SDL pick the best available renderer (all SDL3 renderers but "software" are hardware accelerated).
            _renderer = SDL_CreateRenderer( _window, nullptr );
            if ( _renderer == nullptr ) {
                ERROR_LOG( "Failed to create a window renderer of " << resolutionInfo.gameWidth << " x " << resolutionInfo.gameHeight
                                                                    << " size. The error: " << SDL_GetError() )
                clear();
                return false;
            }

            if ( !SDL_SetRenderDrawColor( _renderer, 0, 0, 0, SDL_ALPHA_OPAQUE ) ) {
                ERROR_LOG( "Failed to set default color for renderer. The error description: " << SDL_GetError() )
            }

            if ( !SDL_SetRenderTarget( _renderer, nullptr ) ) {
                ERROR_LOG( "Failed to set render target to window. The error description: " << SDL_GetError() )
            }

            // Letterboxed scaling of the game canvas to the window, as SDL_RenderSetLogicalSize() did in SDL2.
            if ( !SDL_SetRenderLogicalPresentation( _renderer, resolutionInfo.gameWidth, resolutionInfo.gameHeight, SDL_LOGICAL_PRESENTATION_LETTERBOX ) ) {
                ERROR_LOG( "Failed to create logical size of " << resolutionInfo.gameWidth << " x " << resolutionInfo.gameHeight
                                                               << " size. The error description: " << SDL_GetError() )
                clear();
                return false;
            }

            // SDL_CreateTextureFromSurface() converts _surface's pixels into whichever format the
            // renderer happens to prefer (commonly ARGB8888, memory byte order B,G,R,A) - a
            // one-time conversion done only at texture creation. Every later frame instead calls
            // SDL_UpdateTexture(), which does NOT convert - it raw-copies _surface->pixels
            // straight into the texture's buffer, assuming the two already share the same byte
            // layout. Our surface's format (XBGR8888, the old SDL2 masks Rmask=0xFF, Gmask=0xFF00, Bmask=0xFF0000) is
            // memory byte order R,G,B,A - i.e. SDL_PIXELFORMAT_ABGR8888, not ARGB8888 - so that
            // per-frame raw copy silently swapped the R and B bytes of every pixel (G and any
            // pixel where R==B, e.g. white/gray, were unaffected - confirmed against a real
            // in-game screenshot showing exactly this pattern: red/orange <-> blue/purple, tan
            // <-> cyan, brown <-> dark blue, but white and gray areas matching). Creating the
            // texture explicitly in the surface's own real format keeps every later raw copy
            // correct regardless of what format the renderer would have otherwise preferred.
            _texture = SDL_CreateTexture( _renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, resolutionInfo.gameWidth, resolutionInfo.gameHeight );
            if ( _texture == nullptr ) {
                ERROR_LOG( "Failed to create a texture of " << resolutionInfo.gameWidth << " x " << resolutionInfo.gameHeight
                                                             << " size. The error: " << SDL_GetError() )
                clear();
                return false;
            }

            // SDL3 sets the scaling filter per texture instead of through the SDL_HINT_RENDER_SCALE_QUALITY hint.
            if ( !SDL_SetTextureScaleMode( _texture, isNearestScaling() ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR ) ) {
                ERROR_LOG( "Failed to set the texture scale mode. The error description: " << SDL_GetError() )
            }

            if ( !_retrieveWindowInfo() ) {
                clear();
                return false;
            }

            _toggleMouseCaptureMode();
            _toggleVSync();

            return true;
        }

        // The game picture is scaled to the window (linearly) whenever the two differ, which blurs it, and that can
        // happen behind the game's back: after Alt+Tab Windows may leave the display in its desktop mode while the
        // game's window is still full-screen in the game's own mode, and a windowed game can be maximised, snapped
        // or moved to a display with another scale. Changing the resolution rebuilt the window, which is why it was
        // the only cure. Called on the window's focus, size and display events.
        void keepWindowSharp() override
        {
            if ( _window == nullptr || _renderer == nullptr ) {
                return;
            }

            const engine4heroes::Size wanted = engine4heroes::Display::instance().screenSize();
            if ( wanted.width <= 0 || wanted.height <= 0 ) {
                return;
            }

            if ( isFullScreen() ) {
                // Only an exclusive mode can be lost; the desktop full-screen mode (nearest scaling, or no mode of
                // the game's size) is meant to scale.
                const SDL_DisplayMode * wantedMode = SDL_GetWindowFullscreenMode( _window );
                const SDL_DisplayMode * current = SDL_GetCurrentDisplayMode( SDL_GetDisplayForWindow( _window ) );
                if ( wantedMode != nullptr && current != nullptr && ( current->w != wantedMode->w || current->h != wantedMode->h ) ) {
                    _setFullScreen( true, wanted );
                    _retrieveWindowInfo();
                }
                return;
            }

            if ( ( SDL_GetWindowFlags( _window ) & SDL_WINDOW_MAXIMIZED ) != 0 ) {
                SDL_RestoreWindow( _window );
            }

            int width = 0;
            int height = 0;
            if ( SDL_GetWindowSize( _window, &width, &height ) && ( width != wanted.width || height != wanted.height ) ) {
                SDL_SetWindowSize( _window, wanted.width, wanted.height );
                SDL_SyncWindow( _window );
            }
            _retrieveWindowInfo();
        }

        bool isMouseCursorActive() const override
        {
            return ( _window != nullptr ) && ( ( SDL_GetWindowFlags( _window ) & SDL_WINDOW_MOUSE_FOCUS ) == SDL_WINDOW_MOUSE_FOCUS );
        }

        bool _retrieveWindowInfo()
        {
            assert( _window != nullptr );

            const SDL_DisplayID displayId = SDL_GetDisplayForWindow( _window );
            if ( displayId == 0 ) {
                ERROR_LOG( "Failed to get the window display. The error description: " << SDL_GetError() )
                return false;
            }

            const SDL_DisplayMode * displayMode = SDL_GetCurrentDisplayMode( displayId );
            if ( displayMode == nullptr ) {
                ERROR_LOG( "Failed to retrieve current display mode. The error description: " << SDL_GetError() )
                return false;
            }

            _currentScreenResolution.width = displayMode->w;
            _currentScreenResolution.height = displayMode->h;

#if defined( TARGET_NINTENDO_SWITCH )
            // On a Nintendo Switch the game is always fullscreen
            _activeWindowROI = { 0, 0, _currentScreenResolution.width, _currentScreenResolution.height };
#else
            SDL_GetWindowPosition( _window, &_activeWindowROI.x, &_activeWindowROI.y );
            SDL_GetWindowSize( _window, &_activeWindowROI.width, &_activeWindowROI.height );
#endif

            return true;
        }

        void _toggleVSync()
        {
            assert( _renderer != nullptr );

            if ( !SDL_SetRenderVSync( _renderer, _isVSyncEnabled ? 1 : SDL_RENDERER_VSYNC_DISABLED ) ) {
                ERROR_LOG( "Failed to " << ( _isVSyncEnabled ? "enable" : "disable" ) << " vsync mode for renderer. The error description: " << SDL_GetError() )
            }
        }

        void _toggleMouseCaptureMode()
        {
            assert( _window != nullptr );

            // To properly support fullscreen mode on devices with multiple displays or devices with notch,
            // it is important to lock the mouse in the application window area.
            SDL_SetWindowMouseGrab( _window, isFullScreen() );
        }

        void _setFullScreen( const bool enable, const engine4heroes::Size & screenSize )
        {
            assert( _window != nullptr );

            if ( enable ) {
                // A null mode means full-screen at desktop resolution (SDL2's SDL_WINDOW_FULLSCREEN_DESKTOP).
                const SDL_DisplayMode * fullScreenMode = nullptr;

#if defined( _WIN32 )
                // We force fullscreen at desktop resolution for nearest scaling to disable hardware scaling of game resolution by the monitor.
                // Otherwise switch the display to the mode closest to the screen size (SDL2's exclusive SDL_WINDOW_FULLSCREEN).
                SDL_DisplayMode exclusiveMode;
                if ( !isNearestScaling() && !engine4heroes::cursor().isSoftwareEmulation() && screenSize.width > 0 && screenSize.height > 0 ) {
                    if ( SDL_GetClosestFullscreenDisplayMode( SDL_GetDisplayForWindow( _window ), screenSize.width, screenSize.height, 0.0f, false,
                                                              &exclusiveMode ) ) {
                        fullScreenMode = &exclusiveMode;
                    }
                    else {
                        ERROR_LOG( "Failed to find a full-screen mode of " << screenSize.width << " x " << screenSize.height
                                                                           << " size. The error description: " << SDL_GetError() )
                    }
                }
#else
                (void)screenSize;
#endif

                if ( !SDL_SetWindowFullscreenMode( _window, fullScreenMode ) ) {
                    ERROR_LOG( "Failed to set the full-screen mode. The error description: " << SDL_GetError() )
                }
            }

            if ( !SDL_SetWindowFullscreen( _window, enable ) ) {
                ERROR_LOG( "Failed to " << ( enable ? "enter" : "leave" ) << " full-screen mode. The error description: " << SDL_GetError() )
            }

            // Full-screen changes are asynchronous in SDL3; wait for them so the window flags and size are up to date.
            SDL_SyncWindow( _window );
        }

        void _syncFullScreen()
        {
            if ( isFullScreen() == BaseRenderEngine::isFullScreen() ) {
                return;
            }

            BaseRenderEngine::toggleFullScreen();

            assert( isFullScreen() == BaseRenderEngine::isFullScreen() );
        }
    };

}

namespace engine4heroes
{
    Display::Display()
        : _engine( RenderEngine::create() )
        , _cursor( RenderCursor::create() )
    {
        // Do nothing.
    }

    void Display::resize( int32_t width_, int32_t height_ )
    {
        assert( width_ == width() && height_ == height() );

#ifdef NDEBUG
        (void)width_;
        (void)height_;
#endif
    }

    void Display::setResolution( ResolutionInfo info )
    {
        if ( width() > 0 && height() > 0 && info.gameWidth == width() && info.gameHeight == height() && info.screenWidth == _screenSize.width
             && info.screenHeight == _screenSize.height ) // nothing to resize
            return;

        const bool isFullScreen = _engine->isFullScreen();

        // deallocate engine resources
        _engine->clear();

        _prevRoi = {};

        // allocate engine resources
        if ( !_engine->allocate( info, isFullScreen ) ) {
            clear();
        }

        Image::resize( info.gameWidth, info.gameHeight );
        Image::reset();

        _screenSize = { info.screenWidth, info.screenHeight };
    }

    void Display::resetRenderer()
    {
        const bool isFullScreen = _engine->isFullScreen();

        // deallocate engine resources
        _engine->clear();

        _prevRoi = {};

        ResolutionInfo res( width(), height(), _screenSize.width, _screenSize.height );

        // allocate engine resources
        if ( !_engine->allocate( res, isFullScreen ) ) {
            clear();
        }
    }

    void Display::setWindowPos( const Point point )
    {
        _engine->setWindowPos( point );
    }

    Display & Display::instance()
    {
        static Display display;
        return display;
    }

    void Display::render( const Rect & roi )
    {
        Rect temp( roi );
        if ( !getActiveArea( temp, width(), height() ) ) {
            return;
        }

        // A composed picture (moved windows over a live backdrop) goes on screen whole.
        if ( _compositor ) {
            if ( const Image * shown = _compositor( *this ) ) {
                const Rect full{ 0, 0, width(), height() };
                if ( _cursor->isVisible() && _cursor->isSoftwareEmulation() && !_cursor->_image.empty() ) {
                    Image withCursor;
                    Copy( *shown, withCursor );
                    const Sprite & cursorImage = _cursor->_image;
                    Blit( cursorImage, withCursor, cursorImage.x(), cursorImage.y() );
                    _engine->render( withCursor, full );
                }
                else {
                    _engine->render( *shown, full );
                }
                if ( _postprocessing ) {
                    _postprocessing();
                }
                _prevRoi = full;
                return;
            }
        }

        if ( _cursor->isVisible() && _cursor->isSoftwareEmulation() && !_cursor->_image.empty() ) {
            const Sprite & cursorImage = _cursor->_image;
            Rect cursorROI( cursorImage.x(), cursorImage.y(), cursorImage.width(), cursorImage.height() );

            if ( _cursor->_keepInScreenArea ) {
                cursorROI.x = std::clamp( cursorROI.x, 0, width() - cursorROI.width );
                cursorROI.y = std::clamp( cursorROI.y, 0, height() - cursorROI.height );
            }

            const Sprite backup = Crop( *this, cursorROI.x, cursorROI.y, cursorROI.width, cursorROI.height );
            Blit( cursorImage, 0, 0, *this, cursorROI.x, cursorROI.y, cursorROI.width, cursorROI.height );

            // ROI must include cursor's area as well, otherwise cursor won't be rendered.
            if ( !backup.empty() && getActiveArea( cursorROI, width(), height() ) ) {
                temp = getBoundaryRect( temp, cursorROI );
            }

            _renderFrame( temp );

            if ( _postprocessing ) {
                _postprocessing();
            }

            Copy( backup, 0, 0, *this, backup.x(), backup.y(), backup.width(), backup.height() );
        }
        else {
            _renderFrame( temp );

            if ( _postprocessing ) {
                _postprocessing();
            }
        }

        _prevRoi = temp;
    }

    void Display::updateNextRenderRoi( const Rect & roi )
    {
        _prevRoi = getBoundaryRect( _prevRoi, roi );
        getActiveArea( _prevRoi, width(), height() );
    }

    void Display::_renderFrame( const Rect & roi ) const
    {
        if ( _preprocessing && _preprocessing() ) {
            // Pre-processing step is applied to the whole image so we forcefully render the full frame.
            _engine->render( *this, { 0, 0, width(), height() } );
            return;
        }

        // Make sure that we update the previously rendered area to avoid any ghost effect artefacts.
        _engine->render( *this, getBoundaryRect( roi, _prevRoi ) );
    }

    void Display::release()
    {
        _engine->clear();
        _cursor.reset();
        clear();

        _prevRoi = {};
    }

    bool Cursor::isFocusActive()
    {
        return engine().isMouseCursorActive();
    }

    BaseRenderEngine & engine()
    {
        const engine4heroes::Display & display = Display::instance();

        assert( display._engine );

        return *( display._engine );
    }

    Cursor & cursor()
    {
        const engine4heroes::Display & display = Display::instance();

        assert( display._cursor );

        return *( display._cursor );
    }
}
