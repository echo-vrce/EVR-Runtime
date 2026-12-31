// The CDN feature's order of work (cdn_quest.h).
//
// Start (the loader's thread, before libr15 is there) reads the switch and lets a thread of its own read the packs: put
// the last downloads in use, merge the manifests, register the textures. The game's first open of a file that a pack may
// replace waits for that thread (cdn_redirect.cpp). HookGame swaps the opens as soon as libr15 is in memory.
#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <ctime>
#include <exception>
#include <thread>

#include "features/cdn/cdn_content_quest.h"
#include "features/cdn/cdn_quest.h"
#include "features/cdn/cdn_redirect.h"
#include "features/combat/content_switch.h"
#include "features/maps/maps_quest.h"
#include "features/mapscripts/mapscripts_quest.h"
#include "game/switches.h"
#include "platform/platform.h"
#include "updates/channel_after_login.h"

namespace evr::quest::cdn {
namespace {

using evr::Log;
using evr::LogLevel;

std::atomic<bool> g_on{false};
std::atomic<unsigned> g_frames{0};
std::atomic<bool> g_snowOnly{false};
Settings g_settings;  // set by Start, before g_on
bool (*g_mapsListed)(const std::vector<std::string>&) = nullptr;

constexpr unsigned kGoodAfterFrames = 600;  // about 8 s of the game's loop: the menu's level has loaded

/// A season flag of the player's own (test builds): the combat layer then mounts its own Christmas package.
bool OwnSeason(const std::string& files) {
    for (const char* season : {"xmas", "hall", "summ"})
        if (::access((files + "/afk/season." + season).c_str(), F_OK) == 0) return true;
    return false;
}

void Prepare(const std::string& root) {
    InUse u;
    PackCounts n;
    try {
        const std::string files = root.substr(0, root.rfind('/'));  // <media>/files
        const bool go = BeginStart(g_settings);
        std::vector<Pack> packs = Prepare(g_settings);
        if (OwnSeason(files))
            for (auto it = packs.begin(); it != packs.end();) {
                if (it->content != kChristmasId) {
                    ++it;
                    continue;
                }
                Log(LogLevel::Info, "[EVR.CDN] %s left off: files/afk has a season flag of its own", it->path.c_str());
                it = packs.erase(it);
            }
        if (go) {
            for (const Pack& p : packs)
                if (p.part == Part::kEffects) g_snowOnly.store(true);
            const std::time_t now = std::time(nullptr);
            std::tm day{};
            ::localtime_r(&now, &day);
            const bool textures = switches::Decide(root, "resources").stageB;
            u = BuildInUse(packs, files + kDataBelowFiles, g_settings.privateDir + "/served", day.tm_mon + 1, day.tm_mday,
                           switches::Decide(root, "friendspanel").stageB);
            if (textures && !u.data.empty()) n = ServePacks(packs, root, u.chassis);
            if (!u.christmas.plan.empty()) maps::UseChristmas(u.christmas.plan, u.christmas.key, u.christmas.from, u.christmas.to);
            if (!textures) Log(LogLevel::Warning, "[EVR.CDN] no textures and items: the resources feature does not serve");
        }
    } catch (const std::exception&) {
        Log(LogLevel::Warning, "[EVR.CDN] out of memory or a bad file: no pack is used");
        u = InUse{};
    }
    const std::size_t files = u.data.size(), side = u.side.size(), packs = u.packs.size();
    mapscripts::Use(u.programs);
    if (SetInUse(std::move(u)))
        Log(LogLevel::Info, "[EVR.CDN] ready: %zu packs, %zu data files, %zu side files, %zu textures, %zu items, %zu release cosmetics, %zu fixes", packs,
            files, side, n.textures, n.items, n.chassis, n.fixes);
}

std::string ContentChannel() {
    using Fn = std::size_t (*)(unsigned char*, std::size_t);
    void* loader = ::dlopen("libevr_loader.so", RTLD_NOW | RTLD_NOLOAD);
    const auto fn = loader == nullptr ? nullptr : reinterpret_cast<Fn>(::dlsym(loader, "EvrUpdateChannel"));
    if (loader != nullptr) ::dlclose(loader);  // it stays: the app links it
    unsigned char b[32] = {};
    const std::size_t n = fn == nullptr ? 0 : fn(b, sizeof b);
    return n > 0 && n <= sizeof b ? std::string(reinterpret_cast<char*>(b), n) : std::string();
}

}  // namespace

std::string LoaderChannel() {
    const std::string channel = ContentChannel();
    if (channel != "beta") return channel;
    // The loader's file, one above the runtime's data. Read once: a later answer is the next start's.
    static const std::string kept = evr::ReadFile(evr::DataDir() + "/../channel.json");
    return evr_updates::ShownChannel(channel, kept);
}

void Start(const std::string& root) {
    const std::string data = evr::DataDir();
    if (data.empty() || root.rfind('/') == std::string::npos) return Log(LogLevel::Warning, "[EVR.CDN] off: no data folder");
    g_settings = ReadSettings(root, data);
    g_settings.loaderChannel = &ContentChannel;
    if (!combat::Wanted(root, "combat")) g_settings.unwanted.insert("combat");
    if (!combat::LobbyWanted(root)) g_settings.unwanted.insert(kCombatLobby);
    if (!combat::Wanted(root, "maps")) g_settings.unwanted.insert(kChristmasId);
    if (!combat::MapsWanted(root)) g_settings.unwanted.insert(kCdnMaps);
    if (g_mapsListed != nullptr) g_settings.mapsListed = g_mapsListed;
    if (!switches::Decide(root, "cdn").stageB || !g_settings.on) {
        if (Unlist(g_settings)) Log(LogLevel::Info, "[EVR.CDN] off: the loader stops using the packs from the next start");
        Log(LogLevel::Info, "[EVR.CDN] off (%s)", g_settings.on ? "evr-off-cdn or evr-look-cdn" : "config.json \"cdn\": false");
        return;
    }
    g_on.store(true);
    if (switches::Decide(root, "speed").stageB) ServeSpeed(g_settings.privateDir);
    std::thread([root] { Prepare(root); }).detach();
    HookRuntimeOpens();
}

void WhenMapsAreListed(bool (*listener)(const std::vector<std::string>&)) { g_mapsListed = listener; }

void HookVrapi() {
    if (g_on.load()) HookRuntimeOpens();
}

void HookGame() {
    if (!g_on.load()) return;
    HookGameOpens();
    HookRuntimeOpens();  // the loader may have brought in another one since
}

void Install(const std::string& root, void* libr15, std::uint64_t bias) {
    InstallObservers(root, libr15, bias);
    if (!g_on.load()) return;
    HookRuntimeOpens();
    InstallTerminal(libr15, bias, root);
    StartDownloads(g_settings);
}

bool CombatForSnowOnly() { return g_snowOnly.load(); }

void UseContent(const char* id, bool use) {
    if (!g_on.load()) return;
    SetWanted(id, use);
    std::thread([] { StartIsGood(g_settings); }).detach();
}

void OnFrame() {
    if (!g_on.load(std::memory_order_relaxed)) return;
    if (g_frames.load(std::memory_order_relaxed) < kGoodAfterFrames && ++g_frames == kGoodAfterFrames) {
        std::thread([] { StartIsGood(g_settings); }).detach();
        const Opens o = Served();
        Log(o.manifest ? LogLevel::Info : LogLevel::Warning, "[EVR.CDN] the game runs; opened from the packs: %llu%s", o.served,
            o.manifest ? "" : "; NOT the merged manifest");
    }
    TerminalFrame();
}

}  // namespace evr::quest::cdn
