// The AtlasCDN client for Quest: runtime/src/cdn/cdn_pc.cpp's download side on the Quest platform layer
// (runtime/quest/platform: evr::Http, ReadFile, WriteFileAtomic, MakeDirs, Sha256Hex, Ed25519), over the same
// platform-free cdn_index.h and cdn_catalog.h. Names follow cdn_pc.cpp (Fetch, State, LastSerial, SaveSerial, Apply,
// CachedFiles, Boot, Refresh, Worker, Start).
//
// What it does, as on PC: fetch the signed index (GET <base>/evr/cdn/index with the Bearer token, the static
// <base>/evr/cdn/index.signed.json on a 404), check its Ed25519 signature against the pinned keys (keys/cdn_pinned.txt,
// several keys allowed, threshold 1), refuse a lower serial than the last one accepted for the same guild, take the
// entries for platform "quest" (or none), fetch each file from <base>/evr/cdn/files/<sha256> with a size cap of
// size + 1, accept it only when its size and SHA-256 match, cache it under <data>/cdn/files/<sha256>, and at boot open
// the cached index again and re-verify every cached file by hash before using it.
//
// The handing-over side (lane Q2), as cdn_pc.cpp Apply/Serve: with Settings::hand_over, every resource entry this
// client serves gets ONE transform in the resources registry (features/resources, lane R1) for its (type, name),
// registered the first time the key is served and kept for the process; the transform reads the client's table at
// each load, so a newer list's bytes are served at the next load and a dropped entry lets the stock bytes through.
// The Quest texture types (kAndroid descriptor / payload) use the registry's Quest key (name + buffer index); any
// other type the PC key. A key that has a local file res-<type>-<name>.bin in the EVR folder is left to that file.
// The names set (new texture names) is NOT mounted on Quest: README "Names the game does not know".
//
// OFF by default, three ways: Start runs the client only when the file evr-on-cdn exists in the EVR folder AND
// <EVR folder>/evr-cdn.json names a base address ({"cdn_base": "https://..."}) AND the registry serves (the file
// evr-on-resources, and neither evr-off-resources nor evr-nohook-AsyncResourceIOCallback). Otherwise one log line
// naming what is missing, and no request.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "cdn/cdn_index.h"

namespace evr::quest::cdn {

using Key = std::pair<std::uint64_t, std::uint64_t>;  // (type, name)
using Blob = std::shared_ptr<const std::string>;

constexpr const char* kPlatform = "quest";  // the index entries this client takes (cdn_index.h)

struct Settings {
    std::string dir;                        // the cache folder (Start: evr::DataDir() + "/cdn")
    std::string base;                       // base address, no trailing '/'; empty: Refresh sends nothing
    std::function<std::string()> token;     // the Bearer for the index; null or "": none sent
    std::vector<evr_cdn::PinnedKey> keys;   // Start: keys/cdn_pinned.txt compiled in; a test passes its own
    std::function<std::uint64_t()> now;     // unix seconds; null: time(nullptr)
    // Lane Q2: hand every served resource to the resources registry (Start: true). A client with hand_over must live
    // as long as its registrations (the process): the registry keeps calling it.
    bool hand_over = false;
    std::string root;                       // the EVR folder, for the local-file rule; empty: no local files
};

// Counts of the last hand-over (also for tests).
struct HandOver {
    std::size_t registered = 0;      // transforms registered by this client so far (one per key)
    std::size_t served = 0;          // resource keys the registry serves from the current list
    std::size_t stock_names = 0;     // of those: overrides of a name the game already has
    std::size_t new_names = 0;       // of those: texture names only a mounted names set would make the game request
    std::size_t local_file = 0;      // keys left to a local res-<type>-<name>.bin file
    std::size_t released = 0;        // byte buffers of the previous list let go by the last Apply
};

class Client {
public:
    explicit Client(Settings s);
    // The last verified index from the cache, its files re-verified by hash. Sends no request.
    void Boot();
    // One refresh. True when an index was read and accepted (or was unchanged).
    bool Refresh();

    Blob Lookup(std::uint64_t type, std::uint64_t name) const;  // null: not served
    std::size_t Serving() const;
    std::uint64_t Applied() const;  // the last applied serial + 1; 0: none yet
    std::string AppliedGuild() const;
    std::vector<std::uint64_t> Names() const;  // texture names the Quest names set would list (cdn_catalog.h)
    HandOver LastHandOver() const;
    // The registry's transform body (cdn_pc.cpp Serve): the current list's bytes for `key`, else false (stock).
    bool Serve(const Key& key, const void** out, std::uint64_t* outSize) const;

private:
    Blob Fetch(const evr_cdn::Entry& e);
    std::uint64_t LastSerial(const std::string& guild) const;
    void SaveSerial(const std::string& guild, std::uint64_t serial);
    void CachedFiles(const evr_cdn::Index& idx, std::map<Key, Blob>* next, std::map<Key, std::string>* ids) const;
    void Apply(const evr_cdn::Index& idx, std::map<Key, Blob> next, const std::map<Key, std::string>& ids);
    void Register(const evr_cdn::Index& idx, const std::map<Key, Blob>& next, const std::map<Key, std::string>& ids,
                  HandOver* h);
    std::uint64_t Now() const;

    Settings s_;
    mutable std::mutex mutex_;
    std::map<Key, Blob> serving_;  // under mutex_
    std::map<Key, bool> registered_;  // key -> true: our transform is in the registry; false: left to a local file
    HandOver last_;                   // under mutex_
    std::vector<std::uint64_t> names_;
    std::uint64_t applied_ = 0;
    std::string appliedGuild_;
};

// The two switches. True when both are set: *base gets the address. Else false and *why says which is missing.
bool ReadSwitches(const std::string& root, std::string* base, std::string* why);
/// Lane B14: the base when evr-cdn.json has no cdn_base, and the Bearer, both from features/social (as on PC,
/// cdn_pc.cpp:120,340). Unset: no fallback base, no Bearer.
void SetBaseSource(std::function<std::string()> source);
void SetTokenSource(std::function<std::string()> source);
std::function<std::string()> TokenSource();
// The third switch (lane Q2): the registry serves, as features/resources decides it (resources_quest.cpp Install:
// evr-on-resources, and no evr-off-resources, no evr-nohook-AsyncResourceIOCallback). Read from the files because
// game.cpp installs this feature before the registry. False: *why says which.
bool ReadResourcesSwitch(const std::string& root, std::string* why);
// All three; *why names every one that is missing.
bool ReadAllSwitches(const std::string& root, std::string* base, std::string* why);

// Stage B: the client and its worker (Boot, then Refresh every 10 minutes, every minute after a failure).
// `root` = the loader's EVR folder. Logs one line and returns when a switch is off or no key is pinned.
void Start(const std::string& root);

// The feature's one entry point. Stage A (by default): the pass-through observers (cdn_observers.cpp), each one
// switchable off with evr-nohook-<label>. Stage B: Start(root). `libr15` = a dlopen handle on libr15, `bias` = its
// load bias (dlpi_addr); every pin is resolved by dlsym and must equal bias + vaddr (as game.cpp does).
void Install(const std::string& root, void* libr15, std::uint64_t bias);
void InstallObservers(const std::string& root, void* libr15, std::uint64_t bias);

}  // namespace evr::quest::cdn
