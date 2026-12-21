// maps/maps.h: custom and seasonal levels (.kfclvl), through EchoConstruct's map loader built for EVR-Runtime
// (EvrMapLoader.dll, shipped in the release folder beside evr-runtime.dll).
//
// The loader reads the maps in plugins\echomaps\maps\ once at boot and replaces a stock level only while its file
// is there: remove the file and the stock level is back at the next start. It must start before any other hook of
// the runtime's: it checks the stock bytes of every function it patches, and refuses to load at all on a mismatch.
#pragma once

#include <string>

namespace evr_maps {

/// Loads EvrMapLoader.dll and starts it. On a client the lobby's replacement (Christmas) loads only where the game server
/// hosts it (maps/lobby_ask.h); a dedicated server (`server`) loads what it has. False (logged): no map loads and the game runs its stock levels.
bool Start(bool server);

/// "<loader version>" once started, else empty: declared to Atlas at login with the installed maps.
std::string LoaderVersion();

}  // namespace evr_maps
