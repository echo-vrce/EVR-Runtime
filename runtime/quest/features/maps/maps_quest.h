// The Christmas lobby on Quest, as on PC (runtime/src/maps/lobby_ask_pc.cpp): only where the server hosts it, only in its
// season, off with config.json "maps": false, off after it killed the game twice. Off unless `evr-on-maps` is in the EVR
// folder; whatever goes wrong, the normal lobby loads (lobby_swap.h: the mounted manifest is the normal one).
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::maps {

// The Christmas pack is mounted this start, dormant. `plan` = PlanBytes (lobby_swap.h); `key` = what names this pack
// (its sha256): a new pack gets a new go after a crash; from/to = pack.json "season" ("" and "" when null).
// Any thread, any time before the first lobby loads. Without it there is no Christmas lobby.
void UseChristmas(const std::string& plan, const std::string& key, const std::string& from, const std::string& to);

// After the identity check. libr15 = the dlopen handle, bias = its load bias, root = the EVR folder.
void Install(void* libr15, uint64_t bias, const std::string& root);
// Every frame, game thread.
void OnFrame();

// For the server, over the game connection: 1 this game loaded the Christmas lobby, 0 the stock one, -1 the server was
// not asked or did not answer (it is told nothing).
int LobbyToReport();
// Whether the lobby decided on last is the Christmas one: "when": "christmas_lobby" textures follow it. Any thread.
bool ChristmasLobby();

}  // namespace evr::quest::maps
