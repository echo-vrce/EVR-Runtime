// evr-runtime.so entry for the Quest. Loaded by libevr_loader.so (crates/evr-loader-quest) from the active folder,
// which calls EvrRuntimeStart(version). It honours the kill switch, proves the hook engine works in this process,
// then hands over to game/ (wait for libr15, identity, pins, pass-through hooks).
#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <thread>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "crash/crash.h"
#include "crash/freeze.h"
#include "features/arena/arena_quest.h"
#include "features/cdn/cdn_quest.h"
#include "features/foveation/foveation_quest.h"
#include "features/gameheap/gameheap_quest.h"
#include "features/login/login_quest.h"
#include "features/settingspage/settingspage_quest.h"
#include "features/sharpmenu/sharpmenu_quest.h"
#include "features/framewait/framewait_quest.h"
#include "game/game.h"
#include "hook/hook.h"
#include "log/log.h"
#include "platform/platform.h"

#ifndef EVR_QUEST_VERSION
#define EVR_QUEST_VERSION "unknown"
#endif

extern "C" int64_t evr_quest_selfcheck_target(int64_t x);

namespace {

using namespace evr::quest;

std::string Package() {  // an Android app process's cmdline is its package name
    char buf[256] = {0};
    if (FILE* f = std::fopen("/proc/self/cmdline", "r")) {
        const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
        buf[n] = 0;
        std::fclose(f);
    }
    return buf;
}

std::atomic<int> g_detour_runs{0};
void* g_selfcheck_orig = nullptr;
int64_t SelfcheckDetour(int64_t x) {
    ++g_detour_runs;
    return reinterpret_cast<int64_t (*)(int64_t)>(g_selfcheck_orig)(x) + 1000;
}

// Hooks evr_quest_selfcheck_target, checks detour + original, removes the hook, checks the function again.
bool SelfCheck(std::string* why) {
    int64_t (*volatile fn)(int64_t) = &evr_quest_selfcheck_target;
    if (fn(4) != 13) return *why = "target wrong before hooking", false;
    const hook::Result r = hook::Install(reinterpret_cast<void*>(fn), reinterpret_cast<void*>(&SelfcheckDetour),
                                         &g_selfcheck_orig);
    if (!r.ok) return *why = "install: " + r.reason, false;
    const int64_t hooked = fn(4);
    const int64_t orig = reinterpret_cast<int64_t (*)(int64_t)>(g_selfcheck_orig)(4);
    hook::Info info;
    hook::GetInfo(reinterpret_cast<void*>(fn), &info);
    const hook::Result rr = hook::Remove(reinterpret_cast<void*>(fn));
    const int64_t after = fn(4);
    char b[200];
    std::snprintf(b, sizeof b, "hooked=%lld (want 1013) original=%lld (want 13) after=%lld (want 13) detour_runs=%d %s",
                  static_cast<long long>(hooked), static_cast<long long>(orig), static_cast<long long>(after),
                  g_detour_runs.load(), info.near ? "near" : "far");
    *why = b;
    return hooked == 1013 && orig == 13 && after == 13 && g_detour_runs == 1 && rr.ok;
}

// The data folder: `data/` beside this library. The loader copies evr-runtime.so into the app's private files
// (/data/data/<pkg>/files/evr/) and dlopens it there, so this is /data/data/<pkg>/files/evr/data in the game, with no
// package name compiled in; a test program loading the library from /data/local/tmp/<dir> gets <dir>/data.
std::string DataDirBesideSelf() {
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void*>(&DataDirBesideSelf), &info) || !info.dli_fname) return "";
    std::string p = info.dli_fname;
    const size_t slash = p.rfind('/');
    if (slash == std::string::npos) return "";
    return p.substr(0, slash) + "/data";
}

// Sets evr::DataDir and proves it is writable (write, read back, compare). Logs the platform line.
void StartPlatform(const std::string& root) {
    const bool shared = evr::SetLogDir(root);
    const std::string dir = DataDirBesideSelf();
    if (dir.empty() || !evr::MakeDirs(dir)) {
        log::Log("platform FAILED: data folder '%s' cannot be made", dir.c_str());
        return;
    }
    evr::SetDataDir(dir);
    if (!shared) log::Log("evr-runtime.log cannot be written in %s: it stays in the data folder", root.c_str());
    char probe[64];
    std::snprintf(probe, sizeof probe, "evr write-test pid %d", static_cast<int>(getpid()));
    const std::string f = dir + "/write-test";
    const bool wrote = evr::WriteFileAtomic(f, probe);
    const bool same = wrote && evr::ReadFile(f) == probe;
    log::Log("platform ok data=%s write-test %s", dir.c_str(), same ? "ok" : (wrote ? "read-back DIFFERS" : "write FAILED"));
}

// Item 2: one HTTPS GET of https://example.com/ on its own thread, ONLY when <root>/evr-selftest-http exists.
void MaybeHttpSelftest(const std::string& root) {
    if (access((root + "/evr-selftest-http").c_str(), F_OK) != 0) return;  // no file: no request at all
    std::thread([] {
        const evr::HttpReply r = evr::Http("GET", "https://example.com/", "", "", 1u << 20);
        if (r.ok)
            log::Log("selftest http status=%ld sha256=%s bytes=%zu", r.status, evr::Sha256Hex(r.body).substr(0, 8).c_str(),
                     r.body.size());
        else
            log::Log("selftest http FAILED status=%ld (reason in the EVR.HTTP line above)", r.status);
    }).detach();
}

}  // namespace

// The loader's folder (crates/evr-loader-quest/src/lib.rs root()): EVR_ROOT, else /sdcard/Android/media/<pkg>/files/EVR.
std::string Root(const std::string& pkg) {
    const char* e = std::getenv("EVR_ROOT");
    return (e && *e) ? e : "/sdcard/Android/media/" + pkg + "/files/EVR";
}

// Returns 0 when the runtime started (or was switched off by file), 1 when the hook self-check failed (then nothing
// of the game is hooked).
extern "C" __attribute__((visibility("default"))) int EvrRuntimeStart(const char* version) {
    const std::string v = (version && *version) ? version : EVR_QUEST_VERSION;
    const std::string pkg = Package();
    const std::string root = Root(pkg);
    StartPlatform(root);  // first: the log and data folders, before anything reads or writes files
    log::Log("runtime %s (build %s) started pkg=%s root=%s", v.c_str(), EVR_QUEST_VERSION, pkg.c_str(), root.c_str());
    // Kill switch: `adb shell touch <root>/evr-disable` turns every hook off with no reinstall.
    if (access((root + "/evr-disable").c_str(), F_OK) == 0) {
        log::Log("disabled by file (%s/evr-disable): installing nothing", root.c_str());
        return 0;
    }
    // Crash safety (lane CS1, crash/): the [EVR.CRASH] handler and the hook-read guard, one line
    // "crash log on, guard on"; with evr-off-crashlog AND evr-off-guard nothing is installed and no line is logged.
    const std::string logPath = evr::LogPath();
    log::Flush(5000);  // a full log has been moved aside before the crash handler opens the file for itself
    crash::StartSafety(root, logPath);
    freeze::Start(root, logPath);
    std::string why;
    const bool ok = SelfCheck(&why);
    if (ok) log::Log("hook self-check ok (%s)", why.c_str());
    else log::Log("hook self-check FAILED: %s; installing nothing", why.c_str());
    if (!ok) return 1;
    MaybeHttpSelftest(root);
    login::Prepare(root, pkg, v.c_str());  // before libr15 loads: the default config.json, the stored session
    arena::Prepare(root);
    settingspage::Prepare(root);  // before game::Start reads which content packs are wanted
    foveation::Prepare(root);
    framewait::Prepare(root);
    sharpmenu::Prepare(root);  // before the VrApi library starts OpenXR
    gameheap::Prepare(root);
    game::Start(root);  // M2..M7 on its own thread: libr15 is not loaded yet when the loader runs
    crash::MaybeTestCrash(root, 30000);  // TEST-ONLY: evr-test-crash + evr-test-ok, a deliberate fault after 30 s
    return 0;
}

// The loader calls this once the VrApi library in use is loaded, on the thread that loads the game's libraries.
extern "C" __attribute__((visibility("default"))) void EvrRuntimeVrapiReady() {
    cdn::HookVrapi();
    settingspage::HookVrapi();
    sharpmenu::HookVrapi();
    framewait::HookVrapi();
    foveation::HookVrapi();  // after sharpmenu's, whose imports it shares
    game::LibraryReady();
    gameheap::LibraryReady();  // this comes once more after libr15.so, before the game's thread exists
}
