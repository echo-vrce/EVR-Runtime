// Posters, cosmetics and content packs from the public CDN on Quest: the twin of runtime/src/cdn/ (README.md).
//
//   cdn_store_quest    what this headset holds: the manifest, the downloads, cdn.json
//   cdn_content_quest  package sets: the merged manifest, side files
//   cdn_redirect       the game's opens, sent to those files
//   cdn_packs_quest    textures, cosmetic items, item fixes (cdn_pc.cpp)
//   cdn_terminal_quest the lobby's matchmaking terminals while a download runs (cdn_terminal_pc.cpp)
//   cdn_install        the order of it all, the switch, and the way out when a start with packs never gets through
//
// On by default; off with the file evr-off-cdn in the EVR folder (game/switches.h).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "features/cdn/cdn_store_quest.h"

namespace evr::quest::cdn {

// ---- for game/game.cpp ----

/// On the thread that loads the runtime, before libr15 is there: starts reading the packs on a thread of its own.
void Start(const std::string& root);
/// As soon as libr15 is in memory: its opens go through the packs from here on.
void HookGame();

/// The VrApi library in use (EchoCombat's, from a pack) is in memory: its file opens are swapped before the game starts
/// VrApi, when it reads its switches (files/afk/*.on).
void HookVrapi();
/// libr15 is not a known build: nothing is served.
void Refuse();
/// After the identity check: the downloads and the terminals, plus the observer on Attach (cdn_observers.cpp).
void Install(const std::string& root, void* libr15, std::uint64_t bias);
/// Once per frame, on the game-loop thread.
void OnFrame();
/// EchoCombat's pack is there for the Christmas lobby's snow only (Part::kEffects): its scripts are not, so no server may
/// take this client for one that can play Combat. Known once the game has read its data.
bool CombatForSnowOnly();
/// The player wants the content `id` (kCombatLobby, or a pack's) from the next start on, or not. Nothing is deleted or downloaded, and
/// the loader's list changes at once: it is read before this runtime is there. The game runs, so this start counts as good.
void UseContent(const char* id, bool use);
/// False: the game must not send this event (a press on a terminal while content downloads). Game-loop thread.
bool AllowEvent(std::uint64_t space, std::uint64_t event);

/// The loader's update channel ("stable" or "beta"), "" while not known.
std::string LoaderChannel();

// ---- the parts ----

void InstallObservers(const std::string& root, void* libr15, std::uint64_t bias);

/// Registers the textures and items of the posters and cosmetics packs with the resource registry
/// (features/resources). "when": "christmas_lobby" entries win while the Christmas lobby is the one that was loaded.
struct PackCounts {
    std::size_t textures = 0, items = 0, fixes = 0, christmas = 0, chassis = 0;
};
/// `chassis`: the release's chassis and boosters join the item list (InUse::chassis: their models are there to load).
PackCounts ServePacks(const std::vector<Pack>& packs, const std::string& root, bool chassis = false);

/// A poster pack in use brings evr_lobby_poster: the lobby's news board can show it (features/friends, DynLoadApply).
bool HasLobbyPoster();

/// cdn_redirect.h: a content pack's own file afk/<name>, whole; empty when there is none (yet).
std::string SideBytes(const std::string& name);

/// The hooks of the terminals (cdn_pins.h kTerminalPins). Returns how many of its 2 went in; with fewer nothing is held.
int InstallTerminal(void* libr15, std::uint64_t bias, const std::string& root);
/// Its second half, for the addresses found (tests: a stand-in's).
int HookTerminal(void* const* at);
void TerminalFrame();

}  // namespace evr::quest::cdn
