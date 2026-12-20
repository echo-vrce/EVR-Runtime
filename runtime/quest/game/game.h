// The game half of the Quest runtime: wait for libr15.so, check its identity, resolve the pins (pins.h) and install
// pass-through hooks that only log (rate-limited) and call the original.
#pragma once

#include <string>

namespace evr::quest::game {

// Starts a detached thread that does the work; returns at once. `root` is the loader's folder
// (/sdcard/Android/media/<pkg>/files/EVR): a file `evr-nohook-<label>` there skips that one hook.
void Start(const std::string& root);

}  // namespace evr::quest::game
