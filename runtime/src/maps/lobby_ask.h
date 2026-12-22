// maps/lobby_ask.h: the Christmas lobby only where the server hosts it. When mpl_lobby_b2 is about to load and a map
// replaces it, the client asks the server it is joining (lobby_ask_rules.h) and waits a moment for the answer: a yes
// loads the map, anything else the stock lobby.
#pragma once

#include <cstdint>

namespace evr_maps {

/// The game sent `size` bytes from a socket of its own to an IPv4 address (both in network order). Any thread.
void OnGameSend(std::uint32_t ip, std::uint16_t port, const void* data, int size);

/// OnGameSend is being called: without it the server is never known, and the lobby is always the stock one.
void GameSendsSeen();

/// Whether an installed map may replace `level` for the load about to start. Blocks up to half a second, only for the lobby.
bool AllowReplacement(std::uint64_t level);

/// A line of the map loader's log: it says when a match's level replaces the lobby. Any thread.
void OnLoaderLine(const char* line);

/// For the server, over the game connection: 1 this game loaded the Christmas lobby, 0 the stock one, -1 the server
/// was not asked or did not answer (it is told nothing).
int LobbyToReport();

/// The graphics device was lost (`reason`, e.g. DXGI_ERROR_DEVICE_HUNG): if the game is in the Christmas lobby, it stays off while this lobby map is installed (gpu_guard_rules.h). Any thread; the game is about to close.
void OnGpuLost(const char* reason);

}  // namespace evr_maps
