// The AtlasCDN client for Quest (cdn_quest.h). Ported from runtime/src/cdn/cdn_pc.cpp: the same steps in the same
// order, Win32 calls replaced by the Quest platform layer, "pc" replaced by "quest", "\\" by "/".
#include "features/cdn/cdn_quest.h"

#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <utility>

#include <nlohmann/json.hpp>

#include "cdn/cdn_catalog.h"
#include "evr/resources.h"
#include "evr/symbol.h"
#include "features/resources/resources_core.h"
#include "game/switches.h"
#include "platform/platform.h"

namespace evr::quest::cdn {

using evr::Log;
using evr::LogLevel;
using evr_cdn::Entry;
using evr_cdn::Index;

namespace {
// cdn_pc.cpp: kGraceSeconds, a cached index is used at boot this long past expiry.
constexpr std::uint64_t kGraceSeconds = 30ull * 24 * 3600;
constexpr std::size_t kIndexMaxBytes = 4u << 20;  // cdn_pc.cpp Refresh: 4u << 20

bool Verify(const std::uint8_t* sig, const std::uint8_t* key, const std::string& msg) {
    return evr::Ed25519(sig, key, msg);
}

nlohmann::json State(const std::string& dir) {
    nlohmann::json s = nlohmann::json::parse(evr::ReadFile(dir + "/state.json"), nullptr, false);
    return s.is_object() ? s : nlohmann::json::object();
}
}  // namespace

Client::Client(Settings s) : s_(std::move(s)) {
    while (!s_.base.empty() && s_.base.back() == '/') s_.base.pop_back();
}

std::uint64_t Client::Now() const {
    return s_.now ? s_.now() : static_cast<std::uint64_t>(std::time(nullptr));
}

// An entry's file from the cache, else downloaded; null when it can't be had or doesn't match.
Blob Client::Fetch(const Entry& e) {
    const std::string path = s_.dir + "/files/" + e.sha256;
    std::string bytes = evr::ReadFile(path);
    if (bytes.size() == e.size && evr::Sha256Hex(bytes) == e.sha256)
        return std::make_shared<const std::string>(std::move(bytes));
    // Files are public on Atlas (evr_atlascdn.go routes): no Bearer, as on PC. A redirect to another host is followed
    // by evr::Http; the bytes are trusted by the hash below, never by the host that sent them.
    const evr::HttpReply r =
        evr::Http("GET", s_.base + "/evr/cdn/files/" + e.sha256, "", "", static_cast<std::size_t>(e.size) + 1);
#ifdef EVR_CDN_PLANT_BUG_SKIP_HASH  // the test build's planted bug (tests/run_container.sh): must fail a test
    const bool match = r.body.size() == e.size;
#else
    const bool match = r.body.size() == e.size && evr::Sha256Hex(r.body) == e.sha256;
#endif
#ifdef EVR_CDN_PLANT_BUG_HANDOVER_EARLY  // lane Q2's planted bug: a handing-over client takes the bytes unchecked
    if (s_.hand_over && !match && r.ok && r.status == 200 && r.body.size() == e.size)
        return std::make_shared<const std::string>(r.body);
#endif
    if (!r.ok || r.status != 200 || !match) {
        Log(LogLevel::Warning, "[EVR.CDN] %s: file %s not fetched (ok=%d status=%ld size=%zu)", e.id.c_str(),
            e.sha256.c_str(), r.ok ? 1 : 0, r.status, r.body.size());
        return nullptr;
    }
    if (!evr::WriteFileAtomic(path, r.body)) Log(LogLevel::Warning, "[EVR.CDN] %s: cache write failed", e.id.c_str());
    return std::make_shared<const std::string>(r.body);
}

// The last serial accepted per guild (<data>/cdn/state.json).
std::uint64_t Client::LastSerial(const std::string& guild) const {
    const nlohmann::json s = State(s_.dir);
    if (!s.contains("serials") || !s["serials"].is_object()) return 0;
    return s["serials"].value(guild.empty() ? "-" : guild, 0ull);
}

void Client::SaveSerial(const std::string& guild, std::uint64_t serial) {
    nlohmann::json s = State(s_.dir);
    s["serials"][guild.empty() ? "-" : guild] = serial;
    if (!evr::WriteFileAtomic(s_.dir + "/state.json", s.dump(2)))
        Log(LogLevel::Warning, "[EVR.CDN] state.json not written");
}

namespace {
// The registry's key for a Quest texture file type: buffer 0 = descriptor, 1 = payload (resources_quest.cpp:27-28,
// friends_package.h kAndroid); -1: any other type (the PC key of evr/resources.h).
int QuestIndex(std::uint64_t type) {
    return type == nevr_friends_package::kAndroid.descriptor_type ? 0
           : type == nevr_friends_package::kAndroid.payload_type  ? 1
                                                                  : -1;
}
bool IsSpec(std::uint64_t type) { return type == evr_cdn::kCosmeticItemType || type == evr_cdn::kStockFixType; }

// One registration's user data: lives as long as the registration (the process), as cdn_pc.cpp's `new Key`.
struct Reg {
    const Client* client;
    Key key;
};
bool ServeFromClient(const void*, std::uint64_t, const void** out, std::uint64_t* outSize, void* user) {
    const Reg* r = static_cast<const Reg*>(user);
    return r->client->Serve(r->key, out, outSize);
}

// A key no feature registers: UnregisterResource on it removes nothing but takes the registry's write lock, so it
// returns only after every load that was inside the registry (shared lock, resources_core.cpp:182) has finished
// copying the bytes it was given (resources_core.cpp:205-214 copy under that lock).
constexpr std::uint64_t kBarrierKey = evr::Symbol64("evr_cdn_registry_barrier");

std::string Hex16(std::uint64_t v) {
    char b[17];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}
}  // namespace

bool Client::Serve(const Key& key, const void** out, std::uint64_t* outSize) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = serving_.find(key);
    if (it == serving_.end()) return false;
    *out = it->second->data();
    *outSize = it->second->size();
    return true;
}

HandOver Client::LastHandOver() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_;
}

// The registrations a list needs (cdn_pc.cpp Apply's loop over g_registered): one transform per resource key the
// first time it is served. Runs on the client's one thread (Boot, then the worker), never under mutex_ (the registry
// calls Serve, which takes mutex_, while holding its own lock).
void Client::Register(const Index& idx, const std::map<Key, Blob>& next, const std::map<Key, std::string>& ids,
                      HandOver* h) {
    const std::vector<std::uint64_t> fresh = evr_cdn::TextureNames(idx, nevr_friends_package::kAndroid, kPlatform);
    for (const auto& kv : next) {
        const Key& k = kv.first;
        if (IsSpec(k.first)) continue;  // specs, not game resources
        const int index = QuestIndex(k.first);
        auto known = registered_.find(k);
        if (known == registered_.end()) {
            const auto id = ids.find(k);
            const std::string label = "cdn " + (id != ids.end() ? id->second : std::string("?"));
            const std::string local = s_.root.empty() || index < 0
                                          ? std::string()
                                          : s_.root + "/res-" + Hex16(k.first) + "-" + Hex16(k.second) + ".bin";
            if (!local.empty() && access(local.c_str(), F_OK) == 0) {
                // The rule for a collision with a local file: the file on the headset wins, in either install order.
                Log(LogLevel::Info, "[EVR.CDN] %s: left to the local file res-%s-%s.bin (a local file wins)",
                    label.c_str(), Hex16(k.first).c_str(), Hex16(k.second).c_str());
                known = registered_.emplace(k, false).first;
            } else {
                auto* user = new Reg{this, k};
                const bool ok =
                    index >= 0
                        ? evr::quest::resources::RegisterQuestTransform(k.first, k.second, static_cast<std::uint32_t>(index),
                                                                        &ServeFromClient, user, label.c_str())
                        : evr::RegisterResourceTransform(k.first, k.second, &ServeFromClient, user, label.c_str());
                if (!ok) {
                    Log(LogLevel::Warning, "[EVR.CDN] %s: the registry refused the transform", label.c_str());
                    delete user;
                    continue;
                }
                known = registered_.emplace(k, true).first;
                ++h->registered;
            }
        }
        if (!known->second) {
            ++h->local_file;
            continue;
        }
        ++h->served;
        const bool isNew = index >= 0 && std::find(fresh.begin(), fresh.end(), k.second) != fresh.end();
        ++(isNew ? h->new_names : h->stock_names);
    }
}

// cdn_pc.cpp Apply: count the specs, hand the resources to the registry (Settings::hand_over), swap the table, and
// let the previous list's bytes go once no load can still be copying them.
void Client::Apply(const Index& idx, std::map<Key, Blob> next, const std::map<Key, std::string>& ids) {
    std::size_t items = 0, fixes = 0, resources = 0;
    for (const auto& kv : next) {
        std::string error;
        if (kv.first.first == evr_cdn::kCosmeticItemType) {
            evr_cdn::CosmeticItem it;
            if (evr_cdn::ParseCosmeticItem(*kv.second, &it, &error)) ++items;
            else Log(LogLevel::Warning, "[EVR.CDN] cosmetic item %016llx refused: %s",
                     static_cast<unsigned long long>(kv.first.second), error.c_str());
        } else if (kv.first.first == evr_cdn::kStockFixType) {
            evr_cdn::StockFix f;
            if (evr_cdn::ParseStockFix(*kv.second, &f, &error)) ++fixes;
            else Log(LogLevel::Warning, "[EVR.CDN] stock fix %016llx refused: %s",
                     static_cast<unsigned long long>(kv.first.second), error.c_str());
        } else {
            ++resources;
        }
    }
    HandOver h;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        h.registered = last_.registered;
    }
    if (s_.hand_over) Register(idx, next, ids, &h);
    std::map<Key, Blob> old;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        old.swap(serving_);
        serving_ = std::move(next);
        h.released = old.size();
        last_ = h;
    }
    // Before the old bytes are freed: wait until no load still holds a pointer into them (kBarrierKey above).
    if (s_.hand_over) evr::quest::resources::UnregisterResource(kBarrierKey, kBarrierKey);
    old.clear();  // the previous list's buffers are freed here (a Lookup caller holds its own reference)
    Log(LogLevel::Info,
        "[EVR.CDN] serving %zu resources, %zu cosmetic items and %zu stock fixes from index serial %llu (guild %s)%s",
        resources, items, fixes, static_cast<unsigned long long>(idx.serial),
        idx.guildId.empty() ? "-" : idx.guildId.c_str(), s_.hand_over ? "" : "; not handed to the game");
    if (s_.hand_over)
        Log(LogLevel::Info,
            "[EVR.CDN] handed to the registry: %zu keys (%zu stock-name overrides, %zu new names nothing requests "
            "until a names set is mounted), %zu left to local files, %zu transforms registered in all, %zu previous "
            "buffers released",
            h.served, h.stock_names, h.new_names, h.local_file, h.registered, h.released);
}

// The files of `idx` for this platform that the cache already holds and that match (no download).
void Client::CachedFiles(const Index& idx, std::map<Key, Blob>* next, std::map<Key, std::string>* ids) const {
    for (const Entry& e : idx.entries) {
        if (!e.platform.empty() && e.platform != kPlatform) continue;
        if (next->count({e.type, e.name}) != 0) continue;
        std::string bytes = evr::ReadFile(s_.dir + "/files/" + e.sha256);
        if (bytes.size() != e.size || evr::Sha256Hex(bytes) != e.sha256) continue;
        (*next)[{e.type, e.name}] = std::make_shared<const std::string>(std::move(bytes));
        (*ids)[{e.type, e.name}] = e.id;
    }
}

// Boot: the cached index (if any) -> cached files, each re-verified by size and hash. No request.
void Client::Boot() {
    Index idx;
    std::string error;
    const std::string cached = evr::ReadFile(s_.dir + "/index.signed.json");
    const std::uint64_t now = Now();
    const bool have = !cached.empty() && evr_cdn::Open(cached, s_.keys, 1, &Verify,
                                                       now > kGraceSeconds ? now - kGraceSeconds : 0, &idx, &error);
    if (!cached.empty() && !have) Log(LogLevel::Warning, "[EVR.CDN] cached index not used: %s", error.c_str());
    // The Quest platform's descriptor and payload types (cdn_catalog.h / friends_package.h kAndroid).
    std::vector<std::uint64_t> names = evr_cdn::TextureNames(idx, nevr_friends_package::kAndroid, kPlatform);
    Log(LogLevel::Info, "[EVR.CDN] boot: cached index %s, %zu texture names for the names set (not mounted on Quest yet)",
        have ? "verified" : (cached.empty() ? "absent" : "refused"), names.size());
    {
        std::lock_guard<std::mutex> lock(mutex_);
        names_ = std::move(names);
    }
    if (!have) return;
    std::map<Key, Blob> next;
    std::map<Key, std::string> ids;
    CachedFiles(idx, &next, &ids);
    Apply(idx, std::move(next), ids);
    std::lock_guard<std::mutex> lock(mutex_);
    applied_ = idx.serial + 1;
    appliedGuild_ = idx.guildId;
}

// One refresh. `applied_` is the last applied serial + 1 (0: none yet). True when an index was read.
bool Client::Refresh() {
    if (s_.base.empty()) return false;
    const std::string token = s_.token ? s_.token() : std::string();
    evr::HttpReply r = evr::Http("GET", s_.base + "/evr/cdn/index", token, "", kIndexMaxBytes);
    if (r.ok && r.status == 404) r = evr::Http("GET", s_.base + "/evr/cdn/index.signed.json", "", "", kIndexMaxBytes);
    if (!r.ok || r.status != 200) {
        Log(r.status == 404 ? LogLevel::Info : LogLevel::Warning, "[EVR.CDN] index not available (ok=%d status=%ld)",
            r.ok ? 1 : 0, r.status);
        return false;
    }
    Index idx;
    std::string error;
    if (!evr_cdn::Open(r.body, s_.keys, 1, &Verify, Now(), &idx, &error)) {
        Log(LogLevel::Warning, "[EVR.CDN] index refused: %s", error.c_str());
        return false;
    }
    const std::uint64_t last = LastSerial(idx.guildId);
    if (idx.serial < last) {
        Log(LogLevel::Warning, "[EVR.CDN] index refused: serial %llu is older than %llu",
            static_cast<unsigned long long>(idx.serial), static_cast<unsigned long long>(last));
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (applied_ == idx.serial + 1 && appliedGuild_ == idx.guildId) return true;  // unchanged
    }
    evr::MakeDirs(s_.dir + "/files");
    std::map<Key, Blob> next;
    std::map<Key, std::string> ids;
    for (const Entry& e : idx.entries) {
        if (!e.platform.empty() && e.platform != kPlatform) continue;
        // One resource, one file: the first entry wins (Atlas lists the active guild's own assets first).
        if (next.count({e.type, e.name}) != 0) {
            Log(LogLevel::Info, "[EVR.CDN] %s skipped: resource already served by %s", e.id.c_str(),
                ids[{e.type, e.name}].c_str());
            continue;
        }
        if (Blob b = Fetch(e)) {
            next[{e.type, e.name}] = std::move(b);
            ids[{e.type, e.name}] = e.id;
        }
    }
    Apply(idx, std::move(next), ids);
    SaveSerial(idx.guildId, idx.serial);
    if (!evr::WriteFileAtomic(s_.dir + "/index.signed.json", r.body))  // the next boot's files
        Log(LogLevel::Warning, "[EVR.CDN] index.signed.json not written");
    std::lock_guard<std::mutex> lock(mutex_);
    applied_ = idx.serial + 1;
    appliedGuild_ = idx.guildId;
    return true;
}

Blob Client::Lookup(std::uint64_t type, std::uint64_t name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = serving_.find({type, name});
    return it == serving_.end() ? nullptr : it->second;
}
std::size_t Client::Serving() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return serving_.size();
}
std::uint64_t Client::Applied() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return applied_;
}
std::string Client::AppliedGuild() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return appliedGuild_;
}
std::vector<std::uint64_t> Client::Names() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return names_;
}

namespace {
std::function<std::string()>& BaseSource() {
    static auto* f = new std::function<std::string()>;
    return *f;
}
std::function<std::string()>& TokenSourceFn() {
    static auto* f = new std::function<std::string()>;
    return *f;
}
}  // namespace

void SetBaseSource(std::function<std::string()> source) { BaseSource() = std::move(source); }
void SetTokenSource(std::function<std::string()> source) { TokenSourceFn() = std::move(source); }
std::function<std::string()> TokenSource() { return TokenSourceFn(); }

// The switches. PC takes its base from plugins\config.json "cdn_base", else the game's apiservice_host
// (cdn_pc.cpp:116-123 Base, social_pc.cpp Cfg). Quest the same since lane B14: evr-cdn.json "cdn_base", else
// features/social's base (SetBaseSource), which is the game config's apiservice_host unless overridden.
bool ReadSwitches(const std::string& root, std::string* base, std::string* why) {
    const bool on = evr::quest::switches::Decide(root, "cdn").stageB;  // default A (game/switches.h)
    const nlohmann::json c = nlohmann::json::parse(evr::ReadFile(root + "/evr-cdn.json"), nullptr, false);
    std::string b;
    if (c.is_object() && c.contains("cdn_base") && c["cdn_base"].is_string()) b = c["cdn_base"].get<std::string>();
    if (b.empty() && on && BaseSource()) b = BaseSource()();
    while (!b.empty() && b.back() == '/') b.pop_back();
    if (!on || b.empty()) {
        *why = !on && b.empty() ? "no evr-on-cdn file and no cdn_base in evr-cdn.json"
               : !on            ? "no evr-on-cdn file"
                                : "no cdn_base in evr-cdn.json";
        return false;
    }
    *base = b;
    return true;
}

bool ReadResourcesSwitch(const std::string& root, std::string* why) {
    auto has = [&root](const char* f) { return access((root + "/" + f).c_str(), F_OK) == 0; };
    // The same rule as resources::Install (game/switches.h: serve by default since 2026-12-21).
    const evr::quest::switches::Decision sw = evr::quest::switches::Decide(root, "resources");
    if (sw.why == evr::quest::switches::Why::kOffFile) return *why = "evr-off-resources present (the registry is off)", false;
    if (!sw.stageB)
        return *why = "resources " + evr::quest::switches::StageText("resources", sw) +
                      ": the registry does not serve",
               false;
    if (sw.why != evr::quest::switches::Why::kOnFile && has("evr-observe-resources"))
        return *why = "evr-observe-resources present (the registry observes, does not serve)", false;
    if (has("evr-nohook-AsyncResourceIOCallback"))
        return *why = "evr-nohook-AsyncResourceIOCallback present (the registry does not serve)", false;
    return true;
}

bool ReadAllSwitches(const std::string& root, std::string* base, std::string* why) {
    std::string w1, w2;
    const bool a = ReadSwitches(root, base, &w1);
    const bool b = ReadResourcesSwitch(root, &w2);
    if (a && b) return true;
    *why = !a && !b ? w1 + "; " + w2 : !a ? w1 : w2;
    return false;
}

}  // namespace evr::quest::cdn
