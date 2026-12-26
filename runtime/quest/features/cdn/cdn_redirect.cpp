// See cdn_redirect.h.
#include "features/cdn/cdn_redirect.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <link.h>
#include <sys/stat.h>
#include <unistd.h>

#include "features/cdn/cdn_sight.h"
#include "hook/import_hook.h"
#include "platform/platform.h"
#include "platform/private_dir.h"

namespace evr::quest::cdn {
namespace {

using evr::Log;
using evr::LogLevel;

enum State { kPending, kReady, kGivenUp };

std::mutex g_mutex;
std::condition_variable g_changed;
std::atomic<int> g_state{kPending};
InUse g_use;  // written once, before kReady; read without the lock after it
std::atomic<unsigned> g_waitMs{8000};
std::atomic<bool> g_settingUp{false};  // ExpectSetup .. SetupDone
std::atomic<unsigned long long> g_served{0};
std::atomic<bool> g_manifest{false};
std::atomic<const char*> g_empty{nullptr};  // ServeEmpty
std::atomic<bool> g_noEffects{false};  // HideEffects
std::string g_boost;               // ServeSpeed: the file served as cpulvl.on; written before g_speed
std::atomic<bool> g_speed{false};

/// "" when `key` is none of the boost's files.
std::string Speed(const std::string& key) {
    if (!g_speed.load(std::memory_order_acquire)) return {};
    if (key == "cpulvl.on") return g_boost;
    return key == "cpulvllobby.on" || key == "gpulvl.on" || key == "gpulvllobby.on" ? "/dev/null" : "";
}

/// What EchoCombat's library needs to draw particles and the pictures it draws in their place. Without them it leaves the
/// game's empty CreateEffect alone.
bool TurnsEffectsOn(const std::string& key) {
    for (const char* name : {"pfx.on", "fxvfx.on", "fxsprite.on", "volpfx.on"})
        if (key == name) return true;
    return false;
}

/// The table, or null when it did not come in time. Only a path that may be in it waits.
const InUse* Table() {
    if (g_state.load(std::memory_order_acquire) == kPending) {
        std::unique_lock<std::mutex> lock(g_mutex);
        g_changed.wait_for(lock, std::chrono::milliseconds(g_waitMs.load()), [] { return g_state.load() != kPending; });
        if (g_state.load() == kPending) {
            g_state.store(kGivenUp, std::memory_order_release);
            Log(LogLevel::Warning, "[EVR.CDN] the packs were not ready in time: the game runs on its installed data");
        }
    }
    return g_state.load(std::memory_order_acquire) == kReady ? &g_use : nullptr;
}

/// Holds the game's first look at its data until our setup is done (cdn_redirect.h ExpectSetup).
void WaitForSetup(const char* path) {
    if (!g_settingUp.load(std::memory_order_acquire) || path == nullptr || std::strstr(path, "rad15") == nullptr ||
        std::strstr(path, "/manifests/") == nullptr)
        return;
    const auto from = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lock(g_mutex);
    const bool done = g_changed.wait_for(lock, std::chrono::milliseconds(g_waitMs.load()), [] { return !g_settingUp.load(); });
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count();
    if (g_settingUp.exchange(false)) g_changed.notify_all();
    Log(done ? LogLevel::Info : LogLevel::Warning, "[EVR.CDN] the game waited %lld ms for the runtime's setup%s",
        static_cast<long long>(ms), done ? "" : ", which is not done: its menus may be the stock ones");
}

/// "manifests/48037dc70b0ecab2" of ".../_data/5932408047/rad15/android/manifests/48037dc70b0ecab2"; "" for any other.
std::string DataKey(const std::string& path) {
    const std::string at = std::string(kDataBelowFiles) + "/";
    const std::size_t p = path.rfind(at);
    return p == std::string::npos ? std::string() : path.substr(p + at.size());
}

/// "decals.bin" of ".../files/afk/decals.bin".
std::string SideKey(const std::string& path) {
    const std::string at = "/files/afk/";
    const std::size_t p = path.rfind(at);
    return p == std::string::npos ? std::string() : path.substr(p + at.size());
}

/// Whether the player has a season marker of their own beside `path`: then the pack's does not add a second one (two
/// markers = no season at all).
bool OwnMarker(const std::string& path) {
    bool found = false;
    if (DIR* d = ::opendir(path.substr(0, path.rfind('/')).c_str())) {
        while (const dirent* e = ::readdir(d)) found = found || std::strncmp(e->d_name, "season.", 7) == 0;
        ::closedir(d);
    }
    return found;
}

std::string Once(const std::string& path) {  // "//" -> "/": the engine joins its folders with '/'
    std::string out;
    for (char c : path)
        if (c != '/' || out.empty() || out.back() != '/') out += c;
    return out;
}

/// EchoCombat's library has "/data/data/<package>" written in it, which only the headset's first account may use
/// (platform/private_dir.h). "" when `path` is fine as it is.
std::string Own(const char* path) {
    static const unsigned uid = getuid();
    return path == nullptr ? std::string() : OwnPath(path, uid);
}

using OpenFn = int (*)(const char*, int, mode_t);
using FopenFn = std::FILE* (*)(const char*, const char*);
using StatFn = int (*)(const char*, struct stat*);
using AccessFn = int (*)(const char*, int);
using MkdirFn = int (*)(const char*, mode_t);

// What a slot held before, per module: another hook may sit in one of them.
struct Real {
    std::atomic<void*> open{nullptr}, fopen{nullptr}, stat{nullptr}, access{nullptr}, mkdir{nullptr};
};
Real g_real[3];

template <int M>
struct Hooks {
    /// Where to go instead, "" for `path` itself. The game's library asks Android for its folder; only VrApi's needs Own.
    static std::string To(const char* path, bool reads) {
        if constexpr (M == 0) return reads ? Resolve(path) : std::string();
        const std::string own = Own(path);
        const std::string to = reads ? Resolve(own.empty() ? path : own.c_str()) : std::string();
        return to.empty() ? own : to;
    }
    static int Mkdir(const char* path, mode_t mode) {
        const std::string to = Own(path);
        void* f = g_real[M].mkdir.load();
        return (f != nullptr ? reinterpret_cast<MkdirFn>(f) : &::mkdir)(to.empty() ? path : to.c_str(), mode);
    }
    static int Open(const char* path, int flags, mode_t mode) {
        // The game's own thread only: VrApi's library may ask while the linker is locked, which our setup needs.
        if constexpr (M == 0) WaitForSetup(path);
        const std::string to = To(path, (flags & O_ACCMODE) == O_RDONLY && (flags & (O_CREAT | O_TRUNC)) == 0);
        void* f = g_real[M].open.load();
        const char* p = to.empty() ? path : to.c_str();
        return f != nullptr ? reinterpret_cast<OpenFn>(f)(p, flags, mode) : ::open(p, flags, mode);
    }
    static std::FILE* Fopen(const char* path, const char* mode) {
        const std::string to = To(path, mode != nullptr && mode[0] == 'r' && std::strchr(mode, '+') == nullptr);
        void* f = g_real[M].fopen.load();
        return (f != nullptr ? reinterpret_cast<FopenFn>(f) : &std::fopen)(to.empty() ? path : to.c_str(), mode);
    }
    static int Stat(const char* path, struct stat* st) {
        const std::string to = To(path, true);
        void* f = g_real[M].stat.load();
        return (f != nullptr ? reinterpret_cast<StatFn>(f) : static_cast<StatFn>(&::stat))(to.empty() ? path : to.c_str(), st);
    }
    static int Access(const char* path, int mode) {
        const std::string to = To(path, (mode & W_OK) == 0);
        void* f = g_real[M].access.load();
        return (f != nullptr ? reinterpret_cast<AccessFn>(f) : &::access)(to.empty() ? path : to.c_str(), mode);
    }
};

template <int M>
bool Hook(const char* module) {
    struct {
        const char* symbol;
        void* to;
        std::atomic<void*>* real;
    } const all[] = {{"open", reinterpret_cast<void*>(&Hooks<M>::Open), &g_real[M].open},
                     {"fopen", reinterpret_cast<void*>(&Hooks<M>::Fopen), &g_real[M].fopen},
                     {"stat", reinterpret_cast<void*>(&Hooks<M>::Stat), &g_real[M].stat},
                     {"access", reinterpret_cast<void*>(&Hooks<M>::Access), &g_real[M].access}};
    if (M != 0 && EvrAccountOf(getuid()) != 0) {
        void* before = nullptr;
        if (hook::HookImport(module, "mkdir", reinterpret_cast<void*>(&Hooks<M>::Mkdir), &before).ok) g_real[M].mkdir.store(before);
    }
    std::string done, not_done;
    bool open = false;
    for (const auto& h : all) {
        void* before = nullptr;
        const hook::Result r = hook::HookImport(module, h.symbol, h.to, &before);
        if (r.ok) h.real->store(before);
        if (r.ok && std::strcmp(h.symbol, "open") == 0) open = true;
        (r.ok ? done : not_done) += std::string(" ") + h.symbol + (r.ok ? "" : " (" + r.reason + ")");
    }
    Log(open ? LogLevel::Info : LogLevel::Warning, "[EVR.CDN] %s file opens:%s%s%s", module, done.empty() ? " none" : done.c_str(),
        not_done.empty() ? "" : "; not swapped:", not_done.c_str());
    return open;
}

}  // namespace

bool SetInUse(InUse u) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state.load() != kPending) return false;
    g_use = std::move(u);
    g_state.store(kReady, std::memory_order_release);
    g_changed.notify_all();
    return true;
}

std::string OwnPath(const std::string& path, unsigned uid) {
    static const std::string kFirst = "/data/data/";
    if (EvrAccountOf(uid) == 0 || path.compare(0, kFirst.size(), kFirst) != 0) return {};
    return "/data/user/" + std::to_string(EvrAccountOf(uid)) + "/" + path.substr(kFirst.size());
}

std::string Resolve(const char* path) {
    if (path == nullptr || (std::strstr(path, "rad15") == nullptr && std::strstr(path, "/afk/") == nullptr)) return {};
    const std::string p = Once(path);
    if (const std::string key = DataKey(p); !key.empty()) {
        const InUse* t = Table();
        if (t == nullptr) return {};
        const auto it = t->data.find(key);
        if (it == t->data.end()) return {};
        const unsigned long long n = ++g_served;
        if (key == std::string("manifests/") + kStockSet) g_manifest = true;
        if (n <= 12) Log(LogLevel::Info, "[EVR.CDN] %s opened from the packs", key.c_str());
        return it->second;
    }
    if (const std::string key = SideKey(p); !key.empty()) {
        if (g_noEffects.load() && TurnsEffectsOn(key)) return "/dev/null/none";  // never there
        if (const char* empty = g_empty.load(); empty != nullptr && key == empty) return ::access(p.c_str(), F_OK) == 0 ? "" : "/dev/null";
        const InUse* t = Table();
        const auto it = t == nullptr ? std::map<std::string, std::string>::const_iterator{} : t->side.find(key);
        if (t == nullptr || it == t->side.end()) {
            const std::string speed = Speed(key);
            return speed.empty() || ::access(p.c_str(), F_OK) == 0 ? std::string() : speed;
        }
        if (::access(p.c_str(), F_OK) == 0 || (key.rfind("season.", 0) == 0 && OwnMarker(p))) return {};  // the player's own wins
        return it->second;
    }
    return {};
}

std::string SideBytes(const std::string& name) {
    if (g_state.load(std::memory_order_acquire) != kReady) return {};
    if (g_use.ownSight)
        if (std::string own = OwnSight(name); !own.empty()) return own;
    const auto it = g_use.side.find(name);
    return it == g_use.side.end() ? std::string() : evr::ReadFile(it->second);
}

void ServeEmpty(const char* name) { g_empty.store(name); }

void HideEffects() { g_noEffects.store(true); }

bool ServeSpeed(const std::string& folder) {
    if (g_speed.load()) return true;
    MakeFolders(folder);
    const std::string file = folder + "/cpulvl.on";
    // Meta ends a CPU boost after a while: "reboost" asks again every 15 s.
    if (evr::ReadFile(file) != "reboost" && !evr::WriteFileAtomic(file, "reboost")) {
        Log(LogLevel::Warning, "[EVR.CDN] no CPU and GPU boost: its setting cannot be written");
        return false;
    }
    g_boost = file;
    g_speed.store(true, std::memory_order_release);
    return true;
}

bool HookGameOpens() { return Hook<0>("libr15.so"); }

void ExpectSetup() { g_settingUp.store(true, std::memory_order_release); }

void SetupDone() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_settingUp.store(false, std::memory_order_release);
    g_changed.notify_all();
}

int HookRuntimeOpens() {
    static std::mutex mutex;
    static std::vector<std::string> done;  // paths, at most 2: the slots before are kept per module
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<std::string> found;
    dl_iterate_phdr(
        [](dl_phdr_info* info, size_t, void* out) {
            const char* last = info->dlpi_name == nullptr ? nullptr : std::strrchr(info->dlpi_name, '/');
            if (last != nullptr && std::strcmp(last, "/libvrapi.so") == 0)
                static_cast<std::vector<std::string>*>(out)->push_back(info->dlpi_name);
            return 0;
        },
        &found);
    for (const std::string& path : found) {
        if (std::find(done.begin(), done.end(), path) != done.end() || done.size() >= 2) continue;
        if (done.empty() ? Hook<1>(path.c_str()) : Hook<2>(path.c_str())) done.push_back(path);
    }
    return static_cast<int>(done.size());
}

void Refuse() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_state.store(kGivenUp, std::memory_order_release);
    g_changed.notify_all();
}

Opens Served() { return {g_served.load(), g_manifest.load()}; }

bool FriendsPicturesMounted() { return g_state.load(std::memory_order_acquire) == kReady && g_manifest.load() && g_use.friends; }

void ResetRedirectForTests() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_state = kPending;
    g_use = {};
    g_served = 0;
    g_manifest = false;
    g_waitMs = 8000;
    g_settingUp = false;
    g_empty = nullptr;
    g_noEffects = false;
    g_speed = false;
    g_boost.clear();
}
void SetWaitForTests(unsigned ms) { g_waitMs = ms; }

}  // namespace evr::quest::cdn
