// See configswitch_quest.h. The second half defines runtime/src/menu/config_switch_platform.h for the Quest.
#include "features/configswitch/configswitch_quest.h"

#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "crash/guard.h"
#include "evr/events.h"
#include "features/regions/guild_row_quest.h"
#include "features/social/social_token.h"
#include "game/switches.h"
#include "hook/hook.h"
#include "log/log.h"
#include "menu/config_switch.h"
#include "menu/config_switch_platform.h"
#include "platform/platform.h"

namespace evr::quest::configswitch {
namespace {

// CUICanvasInstance::Shutdown(): x0 canvas. Frees the elements and texts; the canvas memory goes after it.
constexpr const char* kShutdownName = "_ZN10NRadEngine17CUICanvasInstance8ShutdownEv";
constexpr std::uint64_t kShutdownVaddr = 0x01a632dc;
constexpr std::uint32_t kShutdownWords[4] = {0xf81b0ffa, 0xa90163f9, 0xa9025bf7, 0xa90353f5};
// CUICanvasInstance::Initialize(): x0 canvas, its resource is loaded. Returns 0 when the canvas is ready.
constexpr const char* kInitializeName = "_ZN10NRadEngine17CUICanvasInstance10InitializeEv";
constexpr std::uint64_t kInitializeVaddr = 0x01a6297c;
constexpr std::uint32_t kInitializeWords[4] = {0xd101c3ff, 0xf90013fa, 0xa90363f9, 0xa9045bf7};
constexpr const char* kLoaderSoname = "libevr_loader.so";

std::atomic<bool> g_on{false};
std::atomic<int> g_gameThread{0};
int (*g_restart)() = nullptr;
std::string g_config;
void* volatile g_shutdown = nullptr;
void* volatile g_initialize = nullptr;

/// The live canvases the game has shown something on, with their asset ids. Held while a text is written, so a canvas
/// cannot be shut down under the write.
std::mutex g_mutex;
std::unordered_map<void*, std::uint64_t>& Live() {
    static auto* m = new std::unordered_map<void*, std::uint64_t>;
    return *m;
}

/// What other threads saw, in order, for the game loop's next pass (g_mutex).
struct Seen {
    enum Kind { kCreated, kVisible, kGone } kind;
    void* canvas;
    std::uint64_t asset;
    std::uint32_t id;
    bool on;
};
constexpr std::size_t kMaxSeen = 1024;
std::vector<Seen>& Waiting() {
    static auto* v = new std::vector<Seen>;
    return *v;
}
std::atomic<bool> g_waiting{false};
void Queue(const Seen& s) {  // g_mutex held
    if (Waiting().size() < kMaxSeen) Waiting().push_back(s), g_waiting.store(true, std::memory_order_release);
}

void Deliver(const Seen& s) {
    if (s.kind == Seen::kCreated) evr_config_switch::OnCanvasCreated(s.canvas, s.asset);
    else if (s.kind == Seen::kGone) evr_config_switch::OnCanvasGone(s.canvas);
    else evr_config_switch::OnElementVisible(s.canvas, s.asset, s.id, s.on);
}
void DeliverWaiting() {  // game-loop thread
    if (!g_waiting.load(std::memory_order_acquire)) return;
    std::vector<Seen> all;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        all.swap(Waiting());
        g_waiting.store(false, std::memory_order_relaxed);
    }
    for (const Seen& s : all) Deliver(s);
}

std::uint64_t AssetOf(void* canvas) {
    const auto at = reinterpret_cast<std::uint64_t>(canvas);
    std::uint64_t resource = 0, name = 0;
    return guard::TryRead(at + regions::kCanvasResourceOffset, &resource, 8) &&
                   guard::TryRead(resource == 0 ? 0 : resource + regions::kResourceNameOffset, &name, 8)
               ? name
               : 0;
}

std::uint64_t ShutdownHook(void* canvas) {
    OnCanvasShutdown(canvas);
    return reinterpret_cast<std::uint64_t (*)(void*)>(g_shutdown)(canvas);
}

std::uint64_t InitializeHook(void* canvas) {
    const std::uint64_t r = reinterpret_cast<std::uint64_t (*)(void*)>(g_initialize)(canvas);
    if (static_cast<std::uint32_t>(r) == 0) OnCanvasCreated(canvas);
    return r;
}

void* Pinned(void* libr15, std::uint64_t bias, const char* name, std::uint64_t vaddr, const std::uint32_t (&words)[4]) {
    void* p = dlsym(libr15, name);
    std::uint32_t w[4] = {};
    if (p == nullptr || reinterpret_cast<std::uint64_t>(p) != bias + vaddr ||
        !guard::TryRead(bias + vaddr, w, sizeof w) || std::memcmp(w, words, sizeof w) != 0)
        return nullptr;
    return p;
}

bool OnGameThread() { return g_gameThread.load(std::memory_order_relaxed) == gettid(); }

}  // namespace

bool Install(const std::string& root, void* libr15, std::uint64_t bias) {
    const switches::Decision sw = switches::Decide(root, "changeconfig");
    const std::string stage = switches::StageText("changeconfig", sw);
    if (!sw.stageB) return log::Log("change config: %s", stage.c_str()), false;
    g_config = social::GameConfigPathFromRoot(root);
    void* loader = dlopen(kLoaderSoname, RTLD_NOW | RTLD_NOLOAD);
    g_restart = reinterpret_cast<int (*)()>(dlsym(loader != nullptr ? loader : RTLD_DEFAULT, "EvrRestart"));
    void* shutdown = Pinned(libr15, bias, kShutdownName, kShutdownVaddr, kShutdownWords);
    void* initialize = Pinned(libr15, bias, kInitializeName, kInitializeVaddr, kInitializeWords);
    const char* missing = g_config.empty()                  ? "the game's config.json has no known place"
                          : g_restart == nullptr            ? "this loader cannot restart Echo"
                          : !regions::CanSetCanvasText()    ? "the canvas text setter is not known"
                          : shutdown == nullptr             ? "the canvas shutdown is not what it should be"
                                                            : nullptr;
    if (missing == nullptr) {
        const hook::Result r = hook::Install(shutdown, reinterpret_cast<void*>(&ShutdownHook), const_cast<void**>(&g_shutdown));
        log::Log("hook changeconfig.CanvasShutdown %s", r.ok ? "ok" : r.reason.c_str());
        if (!r.ok) missing = "its hook was refused";
    }
    if (missing != nullptr) return log::Log("change config: off, the stock menu stays (%s)", missing), false;
    evr_config_switch::Start();
    regions::SetEnableListener(&OnElementVisible);
    evr::OnComponentEvent(&OnComponentEvent);
    g_on = true;
    // Without this one the button gets its text a little later, when the game first changes something on it.
    const hook::Result made = initialize == nullptr ? hook::Result{} : hook::Install(initialize, reinterpret_cast<void*>(&InitializeHook), const_cast<void**>(&g_initialize));
    log::Log("hook changeconfig.CanvasInitialize %s", made.ok ? "ok" : initialize == nullptr ? "off: not what it should be" : made.reason.c_str());
    log::Log("change config: %s", stage.c_str());
    return true;
}

void InstallForTest(const std::string& configPath, int (*restart)()) {
    g_config = configPath;
    g_restart = restart;
    evr_config_switch::Start();
    g_on = true;
}

void OnFrame() {
    if (!g_on.load(std::memory_order_acquire)) return;
    g_gameThread.store(gettid(), std::memory_order_relaxed);
    DeliverWaiting();
    evr_config_switch::Frame();
}

void OnComponentEvent(std::uint64_t space, std::uint64_t event) {
    if (!g_on.load(std::memory_order_acquire) || !OnGameThread()) return;
    DeliverWaiting();  // where the pointer is, before what it clicked
    evr_config_switch::OnEvent(space, event);
}

void OnElementVisible(std::uint64_t canvas, std::uint64_t id, std::uint64_t on) {
    if (!g_on.load(std::memory_order_acquire) || canvas == 0) return;
    const bool here = OnGameThread();
    void* c = reinterpret_cast<void*>(canvas);
    std::uint64_t asset = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const auto it = Live().find(c);
        if (it != Live().end()) asset = it->second;
        else if ((asset = AssetOf(c)) != 0) Live().emplace(c, asset);
        if (!evr_config_switch::Wants(asset)) return;
        if (!here) return Queue({Seen::kVisible, c, asset, static_cast<std::uint32_t>(id), static_cast<std::uint32_t>(on) != 0});
    }
    DeliverWaiting();
    evr_config_switch::OnElementVisible(c, asset, static_cast<std::uint32_t>(id), static_cast<std::uint32_t>(on) != 0);
}

void OnCanvasCreated(void* canvas) {
    if (!g_on.load(std::memory_order_acquire) || canvas == nullptr) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    const std::uint64_t asset = AssetOf(canvas);
    if (asset == 0) return;
    Live()[canvas] = asset;
    if (evr_config_switch::Wants(asset)) Queue({Seen::kCreated, canvas, asset, 0, true});
}

void OnCanvasShutdown(void* canvas) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = Live().find(canvas);
    if (it == Live().end()) return;
    if (evr_config_switch::Wants(it->second)) Queue({Seen::kGone, canvas, 0, 0, false});
    Live().erase(it);
}

}  // namespace evr::quest::configswitch

namespace evr_config_switch::platform {

namespace cs = evr::quest::configswitch;

std::string ConfigPath() { return cs::g_config; }
// Both can hold a login: in the app's private folder, not beside config.json.
std::string PreviousPath() { return evr::DataDir() + "/config.json.evr-prev"; }
std::string CachePath() { return evr::DataDir() + "/evr-configs.json"; }
// Beside config.json: the installer app writes both.
std::string AddedPath() { return cs::g_config.substr(0, cs::g_config.rfind('/') + 1) + "evr-configs-added.json"; }

std::string ReadText(const std::string& path) { return evr::ReadFile(path); }
bool WriteText(const std::string& path, const std::string& text) { return evr::WriteFileAtomic(path, text); }

bool Read(std::uint64_t address, void* out, std::size_t length) {
    return evr::quest::guard::TryRead(address, out, length);
}

bool SetText(void* canvas, std::uint32_t id, const char* text) {
    std::lock_guard<std::mutex> lock(cs::g_mutex);
    return cs::Live().count(canvas) != 0 && evr::quest::regions::SetCanvasText(canvas, id, text);
}

bool RestartGame() {
    cs::g_restart();  // ends the process
    evr::quest::log::Log("change config: Echo did not restart; config.json is written");
    return false;
}

}  // namespace evr_config_switch::platform
