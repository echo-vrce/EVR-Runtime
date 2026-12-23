// Textures and cosmetic items of the CDN's posters and cosmetics packs on Quest: runtime/src/cdn/cdn_pc.cpp over the
// Quest resource registry. A pack's names set and models are in the merged manifest (cdn_content_quest.cpp).
//
// Unlike PC the bytes stay on the storage until the game reads the texture (a headset has little memory): each is read
// and checked against its sha256 then. The game's reader runs on its own threads, one buffer each.
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <utility>

#include "cdn/cdn_catalog.h"
#include "cdn/cdn_pack.h"
#include "cosmetics/cosmetics_items.h"
#include "evr/resources.h"
#include "features/cdn/cdn_quest.h"
#include "features/cosmetics/cosmetics_quest.h"
#include "features/maps/maps_quest.h"
#include "features/resources/resources_core.h"
#include "platform/platform.h"

namespace evr::quest::cdn {
namespace {

using evr::Log;
using evr::LogLevel;
using ull = unsigned long long;
namespace fp = nevr_friends_package;

using Key = std::pair<std::uint64_t, std::uint64_t>;  // (type, name)

struct Texture {  // lives as long as its registration (the process)
    std::string id, file, sha256;
    std::uint64_t size;
};

// Written once by ServePacks, before the transforms are registered; read only after that.
std::vector<evr_cdn::CosmeticItem> g_items;
std::vector<evr_cdn::StockFix> g_fixes;
std::atomic<bool> g_ownPoster{false};  // a poster pack has evr_lobby_poster
std::string g_poster[2];  // evr_lobby_poster's built-in default: descriptor, payload

bool ServeTexture(const void*, std::uint64_t, const void** out, std::uint64_t* outSize, void* user) {
    const auto& t = *static_cast<const Texture*>(user);
    static thread_local std::string bytes;  // valid until this thread's next texture: the handler copies it at once
    bytes = evr::ReadFile(t.file);
    if (bytes.size() != t.size || evr::Sha256Hex(bytes) != t.sha256) {
        Log(LogLevel::Warning, "[EVR.CDN] %s: its file is missing or damaged", t.id.c_str());
        return false;
    }
    *out = bytes.data();
    *outSize = bytes.size();
    return true;
}

bool ServeChristmasTexture(const void* in, std::uint64_t n, const void** out, std::uint64_t* outSize, void* user) {
    return maps::ChristmasLobby() && ServeTexture(in, n, out, outSize, user);  // else the plain one, served before this
}

bool ServePoster(const void*, std::uint64_t, const void** out, std::uint64_t* outSize, void* user) {
    const auto& b = *static_cast<const std::string*>(user);
    *out = b.data();
    *outSize = b.size();
    return true;
}

bool PatchItemList(const void* original, std::uint64_t size, const void** out, std::uint64_t* outSize, void*) {
    static thread_local std::string patched;
    std::vector<std::string> skipped;
    if (!evr_cdn::AppendCosmeticItems(std::string(static_cast<const char*>(original), size), g_items, &patched, &skipped)) {
        Log(LogLevel::Warning, "[EVR.CDN] item list not patched: unexpected layout (%llu bytes)", static_cast<ull>(size));
        return false;
    }
    for (const std::string& n : skipped)
        Log(LogLevel::Warning, "[EVR.CDN] cosmetic item %s skipped (name exists or template missing)", n.c_str());
    const std::size_t renamed = evr_cdn::ApplyStockFixes(&patched, g_fixes);
    *out = patched.data();
    *outSize = patched.size();
    Log(LogLevel::Info, "[EVR.CDN] item list: %zu cosmetic items added, %zu stock items renamed",
        g_items.size() - skipped.size(), renamed);
    return true;
}

// A dark neutral tile until a poster pack has one; made here, no game art.
void BuildDefaultPoster() {
    constexpr std::uint32_t w = 512, h = 256;  // 2:1, the poster's aspect
    const auto block = fp::AstcSolidBlock(0x14, 0x1C, 0x24, 0xFF);
    std::string payload;
    for (std::uint32_t i = 0; i < (w / fp::kAstcBlock) * (h / fp::kAstcBlock); ++i)
        payload.append(reinterpret_cast<const char*>(block.data()), block.size());
    const fp::Bytes d = fp::AndroidTextureDescriptor(w, h, static_cast<std::uint32_t>(payload.size()));
    g_poster[0].assign(reinterpret_cast<const char*>(d.data()), d.size());
    g_poster[1] = std::move(payload);
}

int BufferOf(std::uint64_t type) {
    return type == fp::kAndroid.descriptor_type ? 0 : type == fp::kAndroid.payload_type ? 1 : -1;
}

void Register(std::uint64_t type, std::uint64_t name, evr::ResourceTransform fn, void* user, const std::string& label) {
    const int buffer = BufferOf(type);
    const bool ok = buffer >= 0
                        ? resources::RegisterQuestTransform(type, name, static_cast<std::uint32_t>(buffer), fn, user, label.c_str())
                        : evr::RegisterResourceTransform(type, name, fn, user, label.c_str());
    if (!ok) Log(LogLevel::Warning, "[EVR.CDN] %s: the registry refused it", label.c_str());
}

struct Found {
    evr_cdn::Entry entry;
    std::string file;
};

// Adds a pack's entries for this platform; the first pack that has a resource wins ("when" entries apart).
void ReadPack(const Pack& p, std::map<Key, Found>* plain, std::map<Key, Found>* christmas) {
    const nlohmann::json j = nlohmann::json::parse(evr::ReadFile(p.dir + "/" + evr_cdn::kPackIndex), nullptr, false);
    evr_cdn::Index pack;
    std::string error;
    if (!j.is_object() || !j.contains("schema") || (j["schema"] != 1 && j["schema"] != 2) ||
        !evr_cdn::ParseEntries(j, &pack, &error)) {
        Log(LogLevel::Warning, "[EVR.CDN] %s not used: %s", p.path.c_str(), error.empty() ? "schema" : error.c_str());
        return;
    }
    for (evr_cdn::Entry& e : pack.entries) {
        auto* into = e.when.empty() ? plain : christmas;
        const Key key{e.type, e.name};
        if ((!e.platform.empty() && e.platform != "quest") || into->count(key) != 0) continue;
        const std::string file = p.dir + "/files/" + e.sha256;
        std::uint64_t size = 0;
        if (!IsFile(file, &size) || size != e.size) {
            Log(LogLevel::Warning, "[EVR.CDN] %s: its file is missing or damaged", e.id.c_str());
            continue;
        }
        (*into)[key] = {std::move(e), file};
    }
}

/// The text of a spec (an item or a fix); empty when its bytes are not right.
std::string Spec(const Found& f) {
    std::string text = evr::ReadFile(f.file);
    if (evr::Sha256Hex(text) != f.entry.sha256) text.clear();
    return text;
}

/// Registers one texture; 0 when a local file of the player's stands in for it.
std::size_t ServeOne(const Key& key, const Found& f, const std::string& root, evr::ResourceTransform fn) {
    char local[64];
    std::snprintf(local, sizeof local, "/res-%016llx-%016llx.bin", static_cast<ull>(key.first), static_cast<ull>(key.second));
    if (::access((root + local).c_str(), F_OK) == 0) {
        Log(LogLevel::Info, "[EVR.CDN] %s: left to the local file %s", f.entry.id.c_str(), local + 1);
        return 0;
    }
    Register(key.first, key.second, fn, new Texture{f.entry.id, f.file, f.entry.sha256, f.entry.size}, "cdn " + f.entry.id);
    return 1;
}

}  // namespace

bool HasLobbyPoster() { return g_ownPoster.load(std::memory_order_relaxed); }

PackCounts ServePacks(const std::vector<Pack>& packs, const std::string& root, bool chassis) {
    PackCounts n;
    std::map<Key, Found> all, only;
    for (const Pack& p : packs)
        if (p.content.empty()) ReadPack(p, &all, &only);
    std::map<std::uint64_t, std::string> sources;
    BuildDefaultPoster();
    Register(fp::kAndroid.descriptor_type, evr_cdn::kLobbyPoster, &ServePoster, &g_poster[0], "cdn poster default");
    Register(fp::kAndroid.payload_type, evr_cdn::kLobbyPoster, &ServePoster, &g_poster[1], "cdn poster default");
    g_ownPoster.store(all.count({fp::kAndroid.payload_type, evr_cdn::kLobbyPoster}) != 0);
    for (const auto& [key, f] : all) {
        std::string error;
        if (key.first == evr_cdn::kCosmeticItemType) {
            evr_cdn::CosmeticItem it;
            if (evr_cdn::ParseCosmeticItem(Spec(f), &it, &error)) {
                sources[evr::Symbol64(it.internalName)] = it.source;
                g_items.push_back(std::move(it));
            } else {
                Log(LogLevel::Warning, "[EVR.CDN] cosmetic item %s refused: %s", f.entry.id.c_str(), error.c_str());
            }
            continue;
        }
        if (key.first == evr_cdn::kStockFixType) {
            evr_cdn::StockFix fix;
            if (evr_cdn::ParseStockFix(Spec(f), &fix, &error)) g_fixes.push_back(std::move(fix));
            else Log(LogLevel::Warning, "[EVR.CDN] stock fix %s refused: %s", f.entry.id.c_str(), error.c_str());
            continue;
        }
        n.textures += ServeOne(key, f, root, &ServeTexture);
    }
    for (const auto& [key, f] : only) n.christmas += ServeOne(key, f, root, &ServeChristmasTexture);  // after the plain ones
    n.items = g_items.size();
    if (chassis) {
        std::vector<evr_cdn::CosmeticItem> release = evr_cosmetics::QuestChassisItems();
        n.chassis = release.size();
        g_items.insert(g_items.begin(), std::make_move_iterator(release.begin()), std::make_move_iterator(release.end()));
    }
    n.fixes = g_fixes.size();
    if (n.items + n.chassis + n.fixes > 0)
        for (const std::uint64_t list : {evr_cdn::kRewardItemName, evr_cdn::kRewardItemNameLowspec})
            Register(evr_cdn::kRewardItemType, list, &PatchItemList, nullptr, "cdn items");
    if (!sources.empty()) cosmetics::SetSourceLines(std::move(sources));
    return n;
}

}  // namespace evr::quest::cdn
