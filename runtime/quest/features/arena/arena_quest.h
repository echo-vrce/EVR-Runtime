// Echo Arena: the CPU and GPU speed EchoCombat's library asks for only in Combat maps and the lobby, there too. README.md.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::arena {

/// Before the VrApi library starts OpenXR. The switch is `speed`, as for EchoCombat's own boost.
void Prepare(const std::string& root);
/// Whether the boost is on: then features/settingspage puts its OpenXR hooks in even with its own page off.
bool WantsOpenXr();

/// features/settingspage, for each OpenXR function a VrApi library looks up: xrPerfSettingsSetPerformanceLevelEXT becomes ours.
void SeeFunction(const char* name, void** function);
/// The OpenXR session that runs now; 0: none.
void SetSession(std::uint64_t session);

/// game.cpp, once per RunLoop pass: `game` is the CR15Game. True while an Echo Arena level is loaded and no lobby is.
bool OnFrame(const void* game);

/// The rest of OnFrame. Tests call it with a clock of their own.
void Tick(bool arena, std::uint64_t nowMs);

}  // namespace evr::quest::arena
