// Asks for the microphone and storage before the game starts. Echo declares them and never asks: players had to find them
// in the headset's settings, and a grant that came after the start took a restart.
//
// Android starts the game through libr15's ANativeActivity_onCreate, which makes the game's thread. With a permission
// missing it is held back: Android's own question is shown, what Android tells the window meanwhile is kept, and after the
// answer the game is started in the same process and told the same. Nothing is asked when all is granted.
// Off with the file evr-off-permissions.
#pragma once

#include <cstdint>
#include <string>

struct ANativeActivity;

namespace evr::quest::permissions {

using Create = void (*)(ANativeActivity*, void* saved, std::size_t size);

/// Hooks the game's start. Once, when libr15.so is in memory and before Android calls it.
void Hook(const std::string& root, std::uint64_t bias);

/// The hook's work: starts the game through `game`, now or after the answer. Main thread.
void OnCreate(ANativeActivity* activity, void* saved, std::size_t size, Create game);

}  // namespace evr::quest::permissions
