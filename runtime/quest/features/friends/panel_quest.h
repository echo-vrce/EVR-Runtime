// The FRIENDS panel in the Quest's main menu: what friends_install_pc.cpp and friends_panel_pc.cpp do on PC. The panel's
// logic, canvases and level edits are the shared ones of runtime/src/friends/.
//
// On by default (evr-off-friendspanel: off), and it needs the cdn feature: the avatars' textures are new names, which the game
// only knows from the CDN's merged manifest. Whether that manifest is in use is asked once, when the menu's first table is
// read; without it all seven edits stay out and the stock menu shows (a picture the game does not know unloads the level).
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::friends {

/// Resolves the game's calls and registers the seven edits. Before friends::Install (its observer patches one of the
/// functions checked here) and before updates::Install (its card goes above the panel). `mounted`: the pictures are there.
bool InstallPanel(const std::string& root, void* libr15, std::uint64_t bias, bool (*mounted)());

/// Game-loop thread, once per RunLoop pass, after OnFrame and uitext::OnFrame.
void OnPanelFrame();

/// The listener of evr/events.h: words 0 (symbol) and 3 (component) can come back changed. Game-loop thread.
void OnComponentEvent(std::uint64_t space, std::uint64_t event);

/// Tests: the game's functions as stand-ins.
struct PanelTargets {
    std::uint32_t (*elementId)(void* canvas, std::uint32_t pool, std::uint64_t element) = nullptr;
    void* (*findBehavior)(void* canvas, std::uint64_t type, const void* id) = nullptr;
    void (*apply)(void* behaviour, std::uint64_t texture) = nullptr;
};
void InstallPanelAt(const PanelTargets& t);

}  // namespace evr::quest::friends
