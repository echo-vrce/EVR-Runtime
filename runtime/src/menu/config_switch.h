// menu/config_switch.h: the main menu's CHANGE LOBBY becomes CHANGE CONFIG. Its popup lists the player's saved
// config.json files (set with /echo-config in Atlas's Discord bot); picking another and RESTART restarts Echo on it.
#pragma once

#include <cstdint>

namespace evr_config_switch {

/// PC: hooks the button and popup texts and their clicks. After evr::InstallUiText.
void Install();

// ---- for the platform's half (config_switch_pc.cpp, runtime/quest/features/configswitch) ----

/// Reads the running config and starts the worker that asks Atlas for the saved ones.
void Start();
/// Game-loop thread, once per frame.
void Frame();
/// Game-loop thread: a component event the game has not handled yet; its symbol may be cleared.
void OnEvent(std::uint64_t space, std::uint64_t event);

/// Game-loop thread: the game showed or hid element `id` of `canvas` (`asset`: its resource's asset id). From the
/// canvas visibility hook (menu/regions_pc.cpp).
void OnElementVisible(void* canvas, std::uint64_t asset, std::uint32_t id, int on);

/// Where the platform can tell (Quest), also game-loop thread: the game made a canvas, so the button has its text before
/// the pointer first touches it; and it freed one. Any thread: whether this feature cares about canvases of `asset`.
void OnCanvasCreated(void* canvas, std::uint64_t asset);
void OnCanvasGone(void* canvas);
bool Wants(std::uint64_t asset);

}  // namespace evr_config_switch
