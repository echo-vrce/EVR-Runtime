// menu/config_switch.h: the main menu's CHANGE LOBBY becomes CHANGE CONFIG. Its popup lists the player's saved
// config.json files (set with /echo-config in Atlas's Discord bot); picking another and RESTART restarts Echo on it.
#pragma once

#include <cstdint>

namespace evr_config_switch {

/// Hooks the button and popup texts and their clicks. After evr::InstallUiText.
void Install();

/// Game-loop thread: the game showed or hid element `id` of `canvas` (`asset`: its resource's asset id). From the
/// canvas visibility hook (menu/regions_pc.cpp).
void OnElementVisible(void* canvas, std::uint64_t asset, std::uint32_t id, int on);

}  // namespace evr_config_switch
