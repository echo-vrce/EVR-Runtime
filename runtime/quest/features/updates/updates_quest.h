// The UPDATES card and panel on Quest: a port of runtime/src/updates/updates_pc.cpp onto what the Quest runtime has.
// No game address of its own (updates_pins.h): it rides on the resources registry (level edits), the event detour
// (game.cpp DSendComponentEvent), the frame (game.cpp DR15GameUpdate, x1 == 0) and the SetText detour
// (features/wording DSetText). The pure parts are the PC headers, unchanged: updates_level.h, updates_panel.h.
//
// Stage A (default): observers only. Reads the loader's status (EvrUpdateStatus of libevr_loader.so) and logs its
//   state; logs the panel's events (open, left, right) and the news pop-up's text items as SetText writes them
//   (hashes and counts only, never a text); registers the three level edits as DRY RUNS (each logs whether the PC
//   editor accepts the Quest table and serves nothing). Changes nothing the player sees or the game sends.
// Stage B (file <root>/evr-on-updates): the PC behaviour that the Quest runtime can carry today: the level edits
//   served, the card and pop-up texts swapped as SetText writes them, the pop-up's buttons rewritten while the panel
//   is open, the loader asked to start / skip / relaunch, and boot-ok sent. The loader's start is the only call that
//   can reach a network, and only the loader's own feed, only on a loader built with `net-update` (off by default).
// <root>/evr-off-updates: nothing at all, one line.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace evr::quest::updates {

// The loader's exports (crates/evr-loader-quest/src/lib.rs: EvrUpdateStatus/Start/Skip/Relaunch/BootOk, the PC
// names and ABI). Null fields are resolved by dlsym on libevr_loader.so (RTLD_NOLOAD) then RTLD_DEFAULT.
struct Loader {
  std::size_t (*status)(char* buffer, std::size_t capacity) = nullptr;
  int (*start)() = nullptr;
  int (*skip)() = nullptr;
  int (*relaunch)() = nullptr;
  int (*bootOk)() = nullptr;
};

// `root` = the loader's folder (/sdcard/Android/media/<pkg>/files/EVR). `loader` = null: resolve the exports.
// Returns 0 off, 1 stage A, 2 stage B. Call once, after resources::Install (it registers level transforms).
int Install(const std::string& root, const Loader* loader = nullptr);

// Callbacks from the owners of the hooks (exact integrator lines in README.md). Cheap when Install did not run.
void OnFrame();                                          // once per RunLoop pass (CR15Game::Update with x1 == 0)
void OnComponentEvent(std::uint64_t space, std::uint64_t event);  // before the game handles the event (may rewrite it)
const char* FilterText(std::uint64_t item, const char* text);     // non-null: hand SetText this text instead

// Tests only: forget everything Install did.
void ResetForTests();
// Tests only: loader calls run here synchronously instead of on a detached thread.
void SetSynchronousForTests(bool on);

}  // namespace evr::quest::updates
