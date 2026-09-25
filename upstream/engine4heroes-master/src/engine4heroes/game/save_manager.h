#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace GameSave
{
    struct State
    {
        uint32_t turn{ 0 };
        uint32_t activePlayer{ 0 };
        std::string scenarioId;
        std::vector<uint8_t> payload;
    };

    bool initialize( const char * programPath );
    const std::string & directory();
    // Original game saves supplied with the project, falling back to the
    // engine's own save directory when the original folder is unavailable.
    const std::string & loadDirectory();
    bool saveManual( const std::string & slotName, const State & state );
    bool saveTurnSnapshot( const State & state );
    bool loadManual( const std::string & slotName, State & state );
    bool loadFile( const std::string & path, State & state );
    bool loadLatest( State & state );
    bool loadLastTurn( uint32_t currentTurn, State & state );
    bool runSelfTest( const char * programPath );
}
