// The menu's QUIT on Quest. Echo answers it with nothing but VrApi's old "quit?" window (CVR::ShowSystemUI), which today's
// headsets do not have: the button did nothing. Now it closes the game the way Android does. README.md.
// On by default; off with <root>/evr-off-quit.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::quit {

/// Hooks the game's one call for that window. False: it stays as it is (switched off, or not the known game library).
bool Install(void* libr15, std::uint64_t bias, const std::string& root);

struct Targets {
    void* (*app)() = nullptr;             // the game's android_app
    void (*finish)(void* activity) = nullptr;
    void (*exitNow)() = nullptr;
    int waitMs = 0;                       // how long the game gets to end by itself
};
void InstallAt(const Targets& t);  // tests
void OnQuit();                     // the hook's body

}  // namespace evr::quest::quit
