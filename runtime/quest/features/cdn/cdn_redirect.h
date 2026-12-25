// The game's own opens, sent to the packs' files. libr15 opens its data by path with libc's open(): manifests and
// packages (CSysFile::Open 0xf85538, OpenRead 0xf85790) and the check before a manifest is read (FileExists 0xf85ed0).
// libvrapi (Ducky's runtime) looks at the season's package and at files/afk/ with open, fopen, stat and access. Their
// import slots for those four are swapped (hook/import_hook.h): no instruction is patched, no libr15 address is used, and a
// path that is not in the table goes through as it came. Nothing is written into the player's data.
#pragma once

#include <string>

#include "features/cdn/cdn_content_quest.h"

namespace evr::quest::cdn {

/// The table, once. False when a game thread already gave up waiting for it: then nothing is served in this run.
bool SetInUse(InUse u);

/// Where to open `path` instead, or "" (pure but for the look whether a side file of the player's own is there).
std::string Resolve(const char* path);

/// `path` in the folder of the headset's account that runs the game (uid / 100000), "" when it needs no change.
std::string OwnPath(const std::string& path, unsigned uid);

/// A content pack's own file afk/<name>, whole; empty: no pack in use has it, or the table is not there yet. Never waits.
std::string SideBytes(const std::string& name);

/// From now on files/afk/<name> is there and empty for VrApi's library, unless the player has one: a switch file of
/// EchoCombat's, set without writing into its folder. One name; `name` must stay.
void ServeEmpty(const char* name);

/// From now on VrApi's library finds none of its files that turn particle effects on, not the player's own either.
/// Before HookRuntimeOpens: it reads them once, at its start.
void HideEffects();

/// The same for EchoCombat's CPU and GPU boost (its afk_perflvl_tail.h: combat maps, the lobby and its combat wing, never
/// an Echo Arena level). A file of the player's own or of a pack in use wins. `folder`: where the one that is not empty
/// is written, private to the app. Call it before HookRuntimeOpens. False, one line logged: it cannot be written.
bool ServeSpeed(const std::string& folder);

/// Swaps the slots of libr15.so. False when its open is not swapped. Logs one line.
bool HookGameOpens();
/// Between these two, libr15's first open of a manifest waits (8 s at most). Everything that changes the menu, not only
/// the packs, must be in place before the game loads a level: without EchoCombat's library, which spends 0.6 s of its
/// own, the game was sometimes first and kept its stock menu for the whole run (2026-12-22, "Remove Combat").
void ExpectSetup();
void SetupDone();
/// The same for every libvrapi.so in the process (the APK's may only pass calls on to another one). Those already
/// done are left alone. How many are done.
int HookRuntimeOpens();

/// Nothing is served from now on (another libr15 than the known one).
void Refuse();

/// Times the game opened something served, and whether it was the stock set's manifest.
struct Opens {
    unsigned long long served = 0;
    bool manifest = false;
};
Opens Served();

/// The game runs on a merged manifest that has the FRIENDS panel's pictures.
bool FriendsPicturesMounted();

void ResetRedirectForTests();
void SetWaitForTests(unsigned ms);

}  // namespace evr::quest::cdn
