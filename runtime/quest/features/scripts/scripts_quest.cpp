#include "features/scripts/scripts_quest.h"

#include <dlfcn.h>

#include <atomic>
#include <cstring>

#include "hook/import_hook.h"
#include "log/log.h"

namespace evr::quest::scripts {
namespace {

std::atomic<FindFn> g_find{nullptr};
std::atomic<void*> g_real{nullptr};
std::atomic<bool> g_refused{false};
std::atomic<int> g_logged{0};
constexpr int kLogged = 24;

void* Real(const char* path, int flags) {
    void* f = g_real.load();
    return f ? reinterpret_cast<void* (*)(const char*, int)>(f)(path, flags) : dlopen(path, flags);
}

std::atomic<LoadedFn> g_listeners[4];

void* Tell(void* handle, const std::string& name, const char* path) {
    std::uint8_t* base = nullptr;
    if (handle != nullptr && !g_refused.load() && g_listeners[0].load() != nullptr && (base = BaseOf(handle)) != nullptr)
        for (auto& l : g_listeners)
            if (const LoadedFn fn = l.load()) fn(name, base, path);
    return handle;
}

void* Open(const char* path, int flags) {
    const FindFn find = g_refused.load() ? nullptr : g_find.load();
    const std::string name = ScriptName(path);
    if (find && !name.empty()) {
        char at[1024] = {};
        const std::size_t n = find(name.c_str(), reinterpret_cast<unsigned char*>(at), sizeof at);
        if (n > 0 && n < sizeof at) {
            void* h = Real(at, flags);
            const char* e = h ? nullptr : dlerror();
            if (g_logged.fetch_add(1) < kLogged || !h)
                log::Log("scripts: %s from outside the APK%s%s", name.c_str(), h ? "" : " did NOT load, using the APK's: ", e ? e : "");
            if (h) return Tell(h, name, at);
        }
    }
    void* h = Real(path, flags);
    return name.empty() ? h : Tell(h, name, path);
}

}  // namespace

void OnLoaded(LoadedFn fn) {
    for (auto& l : g_listeners) {
        LoadedFn none = nullptr;
        if (l.load() == fn || l.compare_exchange_strong(none, fn)) return;
    }
}

std::uint8_t* BaseOf(void* handle) {
    const void* at = dlsym(handle, "_Z18load_function_dataRPcyPv");  // every script exports it
    Dl_info info = {};
    return at != nullptr && dladdr(at, &info) != 0 ? static_cast<std::uint8_t*>(info.dli_fbase) : nullptr;
}

std::string ScriptName(const char* path) {
    if (!path) return {};
    const char* last = std::strrchr(path, '/');
    const std::string name = last ? last + 1 : path;
    if (name.size() != 22 || name.compare(0, 3, "lib") != 0 || name.compare(19, 3, ".so") != 0) return {};
    for (std::size_t i = 3; i < 19; ++i)
        if (!((name[i] >= '0' && name[i] <= '9') || (name[i] >= 'a' && name[i] <= 'f'))) return {};
    return name;
}

bool HookGame() {
    void* h = dlopen("libevr_loader.so", RTLD_NOW | RTLD_NOLOAD);
    const auto find = reinterpret_cast<FindFn>(dlsym(h ? h : RTLD_DEFAULT, "EvrFind"));
    if (!find) return log::Log("scripts: no EvrFind in the loader; the APK's own"), false;
    g_find = find;
    void* before = nullptr;
    const hook::Result r = hook::HookImport("libr15.so", "dlopen", reinterpret_cast<void*>(&Open), &before);
    if (r.ok) g_real = before;
    log::Log("scripts: libr15's dlopen %s%s", r.ok ? "asks the loader first" : "NOT swapped: ", r.ok ? "" : r.reason.c_str());
    return r.ok;
}

void Refuse() { g_refused = true; }

void SetFindForTests(FindFn f) { g_find = f; }
void* OpenForTests(const char* path, int flags) { return Open(path, flags); }

}  // namespace evr::quest::scripts
