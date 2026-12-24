// The UPDATES card and panel on Quest: runtime/src/updates/updates_pc.cpp with the same names, texts and rules (the PC's
// updates_level.h, updates_panel.h and news_texture.h, unchanged). It hooks nothing itself: evr/actors.h and evr/events.h
// (features/actors), the resources registry, the frame (game.cpp) and the SetText hook (features/wording) carry it.
//
// Stage B, the default: the card stands where PC has it and shows only while there is an update; a new update opens the
//   panel by itself; UPDATE, RESTART NOW, SKIP and the progress go through the loader's EvrUpdate* exports.
// Stage A (file <root>/evr-look-updates): looks and logs, changes nothing.
// <root>/evr-off-updates: nothing at all; the loader then does not ask the feed either.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace evr::quest::updates {

// The loader's exports (crates/evr-loader-quest/src/lib.rs: EvrUpdateStatus/Start/Skip/Relaunch, the PC
// names and ABI). Null fields are resolved by dlsym on libevr_loader.so (RTLD_NOLOAD) then RTLD_DEFAULT.
struct Loader {
  std::size_t (*status)(char* buffer, std::size_t capacity) = nullptr;
  int (*start)() = nullptr;
  int (*skip)() = nullptr;
  int (*relaunch)() = nullptr;
  std::size_t (*find)(const char* name, char* path, std::size_t capacity) = nullptr;  // EvrFind; may be missing
};

// `root` = the loader's folder (/sdcard/Android/media/<pkg>/files/EVR). `loader` = null: resolve the exports.
// Returns 0 off, 1 stage A, 2 stage B. Call once, after resources::Install (it registers level transforms).
int Install(const std::string& root, const Loader* loader = nullptr);

// Callbacks from the owners of the hooks (exact integrator lines in README.md). Cheap when Install did not run.
void OnFrame();                                          // once per RunLoop pass (CR15Game::Update with x1 == 0)
void OnComponentEvent(std::uint64_t space, std::uint64_t event);  // registered by Install (evr/events.h)
const char* FilterText(std::uint64_t item, const char* text);     // non-null: hand SetText this text instead

// Where changed texts are written (evr::PostUiText, features/uitext). True: taken. Without it the panel shows what it
// showed when it opened.
using PostText = bool (*)(std::uint64_t actor, std::uint64_t item, const std::string& text);
void UseTextWriter(PostText post);

// Fetches a small file over HTTPS: its bytes, "" when there is none (features/cdn's client). Called on a worker. Set before
// Install; without it the update pop-up shows the stock picture.
using GetFile = std::string (*)(const std::string& url, std::size_t maxBytes);
void UseDownloader(GetFile get);

// The texture a picture element is to load instead of `texture`: the offered release's poster in our open panel
// (runtime/src/updates/offer_art.h). features/friends owns the hook on LoadAndApplyTexture and asks here. Any thread.
std::uint64_t PictureFor(std::uint64_t element, std::uint64_t texture);

// Tests only: forget everything Install did.
void ResetForTests();
// Tests only: loader calls run here synchronously instead of on a detached thread.
void SetSynchronousForTests(bool on);

}  // namespace evr::quest::updates
