// A frame that takes longer than one refresh no longer waits for the display on top of its own work. README.md.
#pragma once

#include <string>

namespace evr::quest::framewait {

void Prepare(const std::string& root);
/// Once the VrApi library in use is loaded: its OpenXR calls go through here.
void HookVrapi();

}  // namespace evr::quest::framewait
