#include "features/quit/quit_quest.h"

#include <android/native_activity.h>
#include <dlfcn.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <exception>
#include <thread>

#include "game/switches.h"
#include "hook/hook.h"
#include "log/log.h"

namespace evr::quest::quit {
namespace {

struct Pin {
    const char* mangled;
    std::uint64_t vaddr;
    std::uint32_t code[4];  // the whole function
};
// libr15.so, READ 2026-12-24. ShowSystemUI() is `vrapi_ShowSystemUI(java, 1)`; its only caller is the menu widget's update
// after the global event MenuQuit. App() returns the glue's android_app*.
constexpr Pin kShow{"_ZN10NRadEngine3CVR12ShowSystemUIEv", 0x1a73990, {0x9000e980, 0x91154000, 0x52800021, 0x17d21f65}};
constexpr Pin kApp{"_ZN10NRadEngine8CSysJava3AppEv", 0xf7fb74, {0xd0013f08, 0xf9410d08, 0xf9400100, 0xd65f03c0}};
constexpr std::size_t kActivityAt = 0x18;  // android_app::activity
constexpr int kWaitMs = 10000;

Targets g_game;
std::atomic<bool> g_quitting{false};
void* g_stock = nullptr;

bool Read(const void* at, void* out, std::size_t n) {
    iovec l{out, n}, r{const_cast<void*>(at), n};
    return at != nullptr && process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

void* Resolve(void* libr15, std::uint64_t bias, const Pin& p) {
    void* at = libr15 != nullptr ? dlsym(libr15, p.mangled) : nullptr;
    std::uint32_t code[4] = {};
    if (reinterpret_cast<std::uint64_t>(at) != bias + p.vaddr || !Read(at, code, sizeof code)) return nullptr;
    for (int i = 0; i < 4; ++i)
        if (code[i] != p.code[i]) return nullptr;
    return at;
}

}  // namespace

void InstallAt(const Targets& t) {
    g_game = t;
    g_quitting = false;
}

void OnQuit() {
    if (g_quitting.exchange(true)) return;
    void* activity = nullptr;
    auto* app = static_cast<const char*>(g_game.app());
    if (app == nullptr || !Read(app + kActivityAt, &activity, sizeof activity) || activity == nullptr) {
        g_quitting = false;
        return log::Log("quit: the game's activity is not there: not closed");
    }
    log::Log("quit: the player quits: closing Echo");
    try {
        std::thread([exitNow = g_game.exitNow, ms = g_game.waitMs] {
            usleep(static_cast<useconds_t>(ms) * 1000);
            log::Log("quit: Echo is still there after %d ms: ending the process", ms);
            exitNow();
        }).detach();
    } catch (const std::exception&) {
        log::Log("quit: no thread to watch the end");
    }
    g_game.finish(activity);  // any thread. Then as when Android closes Echo: destroyed, main loop ends, settings saved
}

bool Install(void* libr15, std::uint64_t bias, const std::string& root) {
    const switches::Decision sw = switches::Decide(root, "quit");
    log::Log("quit: stage %s", switches::StageText("quit", sw).c_str());
    if (!sw.stageB) return false;
    void* const show = Resolve(libr15, bias, kShow);
    void* const app = Resolve(libr15, bias, kApp);
    if (show == nullptr || app == nullptr) return log::Log("quit: off: not the known game library"), false;
    InstallAt({reinterpret_cast<void* (*)()>(app), [](void* a) { ANativeActivity_finish(static_cast<ANativeActivity*>(a)); },
               [] { log::Flush(1000), _exit(0); }, kWaitMs});
    const hook::Result r = hook::Install(show, reinterpret_cast<void*>(&OnQuit), &g_stock);
    log::Log("quit: %s", r ? "ready" : r.reason.c_str());
    return r.ok;
}

}  // namespace evr::quest::quit
