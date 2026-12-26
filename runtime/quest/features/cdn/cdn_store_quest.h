// What this headset holds of the public CDN (runtime/src/cdn/cdn_manifest.h): the twin of runtime/src/cdn/cdn_store_pc.cpp.
//
// A worker reads the manifest once per game start, downloads what is missing (at most 6 MB/s, resumable), checks it
// against its sha256 from the disk and unpacks it. The NEXT start puts it in use, before the game reads its data. A
// file the manifest no longer lists goes out of use the same way.
//
//   <EVR folder>/cdn/cdn.json           the state (State)
//   <EVR folder>/cdn/<sha256>.part      a download
//   <EVR folder>/cdn/packs/<sha256>/    packs, unpacked
//   <data>/cdn/lock                     held by the one process that works on the folder (shared storage has no lock)
//
// config.json in the EVR folder (dev, the PC's keys): "cdn": false turns it off; "cdn_channel" picks "stable" or "beta"
// whatever the loader says; "cdn_manifest" and "cdn_url" point it at another manifest and file server (then without the backup server); "cdn_kbps" sets
// another speed cap in KB/s; "cdn_free_mb" plays a storage with so much free space. Nothing read from that file is ever logged.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "cdn/cdn_content.h"
#include "cdn/cdn_fetch.h"
#include "cdn/cdn_progress.h"
#include "cdn/cdn_sig.h"

namespace evr::quest::cdn {

/// In Settings::unwanted and SetWanted, beside the content ids: the Combat section of the lobby ("Remove Lobby Combat" in the
/// game's menu). Without it all of EchoCombat works, the lobby's terminals included; only the section is not there.
inline constexpr const char* kCombatLobby = "combat.lobby";

/// How much of a content pack is in use. Only EchoCombat's is ever less than kAll.
enum class Part {
    kAll,
    kNoLobby,  // all but the lobby's Combat section: the game's own lobby, and its own script, which does not load the section
    // EchoCombat is off (config.json), in the Christmas season: the lobby's snow. The Quest game draws no particles;
    // EchoCombat's VrApi library does, with shaders of its pack. That library, its switches and what the pack adds stay; its
    // scripts and all it changes of the game's own do not, and features/combat keeps it silent.
    kEffects,
};

struct Settings {
    std::string dir;      // <EVR folder>/cdn
    std::string privateDir;  // <data>/cdn: the lock
    bool on = true;
    std::set<std::string> unwanted;  // content ids that are off (config.json): never in use, scripts included; and kCombatLobby
    std::string channel;  // "cdn_channel"; empty: ask `loaderChannel`
    std::string manifest, url;
    std::string backup;   // the same files on another server, for when `url` does not answer; empty: none
    std::uint64_t bytesPerSecond = 6ull << 20;  // a download must not starve the match being played
    std::uint64_t spare = 512ull << 20;         // disk space left alone
    std::function<std::string()> loaderChannel;  // "stable" or "beta"; "" while not known
    // Tests only: free bytes for the folder, pinned keys override, and the waits.
    std::function<bool(std::uint64_t*)> freeBytes;
    std::vector<evr_cdn::PinnedKey> pinnedKeys;  // empty: use built-in keys/cdn_packages_pinned.txt
    unsigned retryMs = 60 * 1000, channelWaitMs = 3 * 60 * 1000;
};

/// The settings for the EVR folder `root` and the runtime's data folder, config.json read.
Settings ReadSettings(const std::string& root, const std::string& dataDir);

/// One line of cdn.json's "in_use", which the loader (libevr_loader.so EvrFind) reads when the process starts, before
/// this runtime runs: the content packs whose files it may hand out, highest priority first.
struct Listed {
    std::string sha256, packJson;  // the folder below packs/, and the sha256 of its pack.json
    Part part = Part::kAll;
    std::vector<std::string> only;  // not kAll: the libraries it may hand out ("only" in cdn.json)
    bool operator==(const Listed& o) const { return sha256 == o.sha256 && packJson == o.packJson && part == o.part && only == o.only; }
};

struct State {
    std::uint64_t manifestSerial = 0;           // highest verified manifest.json.sig serial (anti-rollback)
    std::map<std::string, std::string> wanted;  // CDN path -> sha256, as the last manifest read had it
    std::map<std::string, std::string> packs;   // CDN path -> sha256 of the pack in use
    std::vector<Listed> inUse;                  // as the loader reads it at the next start
    evr_cdn::FetchMemory memory;                // what the servers had (cdn/cdn_fetch.h)
};
State LoadState(const std::string& dir);

struct Pack {
    std::string path, sha256, dir;  // its CDN path, and its unpacked folder
    std::string content;            // the content pack's id; empty: a posters or cosmetics pack
    Part part = Part::kAll;         // as the loader has listed it
};

/// Counts this start; true: go on. False: the last two never reached the game's loop, so this one runs without packs (and
/// the count starts again). Call it before Prepare.
inline constexpr int kBadStarts = 2;
bool BeginStart(const Settings& s);
/// The game runs: this start counts as good.
void StartIsGood(const Settings& s);
/// Whether the content pack `id` (or kCombatLobby) is to be in use from the next start on, whatever Settings::unwanted says. For the lists made
/// from now on: the next one comes from StartIsGood or from the worker.
void SetWanted(const std::string& id, bool wanted);
/// The feature is off: the loader must not go on handing out the packs' scripts. True when it still did this time.
bool Unlist(const Settings& s);
/// Puts what the last run downloaded in use and returns it in path order. Call once, before the game opens its data.
/// A content pack with scripts waits until the loader has read it in "in_use": its data and its scripts go together.
std::vector<Pack> Prepare(const Settings& s);
/// Whether this process has the folder (Prepare tried); without it nothing is downloaded or removed.
bool Owner();

/// The worker's whole job: read the manifest, clean, download until nothing is missing. `passes` 0: until done.
void Work(const Settings& s, int passes = 0);
/// Work on its own low-priority thread.
void StartDownloads(const Settings& s);

/// What the worker is doing now. Any thread.
evr_cdn::Progress CurrentProgress();

bool IsDir(const std::string& path);
bool IsFile(const std::string& path, std::uint64_t* size = nullptr);
void RemoveTree(const std::string& path);
bool MakeFolders(const std::string& path);

/// Tests only: gives the folder up, as the end of the process does.
void ReleaseForTests();
void SetProgressForTests(const evr_cdn::Progress& p);

}  // namespace evr::quest::cdn
