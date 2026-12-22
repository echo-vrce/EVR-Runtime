// The page "EVR-Runtime" in the game's settings menu: texture resolution, refresh rate, flipped hands, no EchoCombat. README.md.
// What there is to pick and how it is kept: runtime/src/menu/evr_settings.h. On by default; off with <root>/evr-off-settingspage.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace evr::quest::settingspage {

/// First, before the content packs are read and before OpenXR starts.
void Prepare(const std::string& root);
/// Once the VrApi library in use is loaded: who asks OpenXR for a refresh rate asks here.
void HookVrapi();
/// After the libr15 identity check, before the menu's level loads.
void Install(void* libr15, std::uint64_t bias);

/// The start counts as good (game/: 600 passes): EchoCombat's hooks are in, the live resize goes in front of them.
void StartIsGood();

/// One function of libr15: its symbol, where it is, how its code begins.
struct Pin {
    const char* symbol;
    std::uint64_t at;
    std::uint32_t code[2];
};
/// Tests: `find` stands for libr15's symbol table and may be given functions of the test's own.
using FindFn = void* (*)(const Pin& pin);
void InstallWith(FindFn find, std::uint64_t bias);
/// The same for the OpenXR loader's xrGetInstanceProcAddr, xrCreateSession and xrDestroySession, and the libraries that import them.
void HookVrapiWith(void* proc, void* newSession, void* endSession, const std::vector<std::string>& libraries);
void SetDeviceForTests(const char* device);

}  // namespace evr::quest::settingspage
