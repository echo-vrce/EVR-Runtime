// The menu's image sharpened by the headset (XR_FB_composition_layer_settings, quality sharpening): Echo renders each
// eye at 1680 x 1760 and the compositor enlarges it to the panel, which leaves text and card edges soft. Only while the
// menu is the place loaded: the GPU has time to spare there. Works with every libvrapi.so built on OpenXR (EchoCombat's,
// our shim, the store's). README.md. On by default; off with <root>/evr-off-sharpmenu.
#pragma once

#include <string>

namespace evr::quest::sharpmenu {

/// First: before OpenXR starts.
void Prepare(const std::string& root);
/// Once the VrApi library in use is loaded: its OpenXR calls go through here.
void HookVrapi();
/// Once per RunLoop pass, on the game thread.
void OnFrame(void* game);

}  // namespace evr::quest::sharpmenu
