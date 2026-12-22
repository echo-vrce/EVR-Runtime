// CHANGE CONFIG on Quest: the main menu's CHANGE LOBBY lists the player's saved config.json files and restarts Echo on
// the one picked. The feature itself is the PC's (runtime/src/menu/config_switch.cpp); this is its platform half.
//
// Off unless `evr-on-changeconfig` is in the EVR folder (game/switches.h). All or nothing: the canvas text setter
// (features/regions), the canvas shutdown hook and the loader's restart must all be there, else the menu stays stock.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::configswitch {

/// After regions::InstallRow (it resolves the text setter). True when CHANGE CONFIG is on.
bool Install(const std::string& root, void* libr15, std::uint64_t bias);

/// Game-loop thread: once per frame, and the listener of evr/events.h (the symbol may be cleared).
void OnFrame();
void OnComponentEvent(std::uint64_t space, std::uint64_t event);

/// The game made `canvas`: a menu button is known from here on, not only once the pointer touches it. Any thread.
void OnCanvasCreated(void* canvas);
/// The game showed or hid element `id` of `canvas` (regions::FilterEnable, before the game does it). Any thread: menu
/// scripts run on task threads too; what those say is handled in the game loop's next pass.
void OnElementVisible(std::uint64_t canvas, std::uint64_t id, std::uint64_t on);
/// The game is about to shut `canvas` down: nothing is written into it after this returns. Any thread.
void OnCanvasShutdown(void* canvas);

/// Tests: the feature on, without hooks, with these files and this restart.
void InstallForTest(const std::string& configPath, int (*restart)());

}  // namespace evr::quest::configswitch
