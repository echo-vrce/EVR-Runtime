#include "features/sharpmenu/sharpmenu_quest.h"

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

#include "crash/guard.h"
#include "features/profiler/place.h"
#include "features/sharpmenu/xr_layers.h"
#include "game/switches.h"
#include "hook/import_hook.h"
#include "hook/openxr_users.h"
#include "log/log.h"

namespace evr::quest::sharpmenu {
namespace {

namespace X = evr::sharpmenu;
using CreateFn = std::int32_t (*)(const X::InstanceInfo*, std::uint64_t*);
using EndFn = std::int32_t (*)(std::uint64_t, const X::FrameEnd*);
struct ExtensionProperties {  // XrExtensionProperties
    std::int32_t type;
    void* next;
    char name[128];
    std::uint32_t version;
};
using ListFn = std::int32_t (*)(const char*, std::uint32_t, std::uint32_t*, ExtensionProperties*);

std::atomic<bool> g_on{false};       // the switch
std::atomic<bool> g_have{false};     // the instance was made with the extension
std::atomic<bool> g_menu{false};
std::atomic<CreateFn> g_create{nullptr};
std::atomic<EndFn> g_end{nullptr};
ListFn g_list = nullptr;
guard::Site g_site("SharpmenuLevels");

bool Offered() {
    std::uint32_t n = 0;
    if (g_list == nullptr || g_list(nullptr, 0, &n, nullptr) != 0 || n == 0 || n > 1024) return false;
    std::vector<ExtensionProperties> all(n, ExtensionProperties{2, nullptr, {}, 0});
    if (g_list(nullptr, n, &n, all.data()) != 0) return false;
    return std::any_of(all.begin(), all.end(), [](const ExtensionProperties& e) { return std::strncmp(e.name, X::kExtension, sizeof e.name) == 0; });
}

std::int32_t DCreateInstance(const X::InstanceInfo* info, std::uint64_t* instance) {
    const CreateFn create = g_create.load();
    if (info == nullptr || info->type != X::kInstanceInfo || info->extensionCount > 256) return create(info, instance);
    std::vector<const char*> names(info->extensions, info->extensions + info->extensionCount);
    if (std::any_of(names.begin(), names.end(), [](const char* e) { return e != nullptr && std::strcmp(e, X::kExtension) == 0; })) {
        const std::int32_t r = create(info, instance);
        g_have.store(r == 0);
        return r;
    }
    if (Offered()) {
        names.push_back(X::kExtension);
        X::InstanceInfo more = *info;
        more.extensionCount = static_cast<std::uint32_t>(names.size());
        more.extensions = names.data();
        const std::int32_t r = create(&more, instance);
        if (r >= 0) {
            g_have.store(true);
            log::Log("sharpmenu: the headset can sharpen layers");
            return r;
        }
        log::Log("sharpmenu: off: OpenXR refused the extension (%d)", r);
    } else {
        log::Log("sharpmenu: off: this headset does not offer %s", X::kExtension);
    }
    return create(info, instance);
}

std::int32_t DEndFrame(std::uint64_t session, const X::FrameEnd* frame) {
    const EndFn end = g_end.load();
    if (!g_have.load(std::memory_order_relaxed) || !g_menu.load(std::memory_order_relaxed)) return end(session, frame);
    X::SharpFrame sharp;
    const X::FrameEnd* const f = sharp.Build(frame);
    const std::int32_t r = end(session, f);
    static bool said = false;
    if (f != frame && r < 0) {  // that frame is lost; never again in this session
        g_have.store(false);
        log::Log("sharpmenu: off: OpenXR refused a sharpened frame (%d)", r);
    } else if (f != frame && !said) {
        said = true;
        log::Log("sharpmenu: the menu is sharpened");
    }
    return r;
}

}  // namespace

void Prepare(const std::string& root) {
    g_on.store(switches::Decide(root, "sharpmenu").stageB);
    if (!g_on.load()) log::Log("sharpmenu: off (evr-off-sharpmenu or evr-look-sharpmenu)");
}

void HookVrapi() {
    if (!g_on.load()) return;
    void* xr = dlopen("libopenxr_loader.so", RTLD_NOW | RTLD_NOLOAD);
    if (xr == nullptr) return log::Log("sharpmenu: off: no OpenXR loader in this process");
    g_list = reinterpret_cast<ListFn>(dlsym(xr, "xrEnumerateInstanceExtensionProperties"));
    g_create.store(reinterpret_cast<CreateFn>(dlsym(xr, "xrCreateInstance")));
    g_end.store(reinterpret_cast<EndFn>(dlsym(xr, "xrEndFrame")));
    if (g_list == nullptr || g_create.load() == nullptr || g_end.load() == nullptr) return log::Log("sharpmenu: off: the OpenXR loader lacks a function");
    int n = 0;
    for (const std::string& lib : hook::VrapiLibraries()) {
        void* before = nullptr;
        if (!hook::HookImport(lib.c_str(), "xrEndFrame", reinterpret_cast<void*>(&DEndFrame), &before).ok) continue;
        if (!hook::HookImport(lib.c_str(), "xrCreateInstance", reinterpret_cast<void*>(&DCreateInstance), &before).ok) {
            hook::UnhookImport(lib.c_str(), "xrEndFrame");
            continue;
        }
        ++n;
    }
    log::Log("sharpmenu: %d VrApi librar%s hooked", n, n == 1 ? "y" : "ies");
}

void OnFrame(void* game) {
    if (!g_have.load(std::memory_order_relaxed)) return;
    static unsigned n = 0;
    if (n++ % 30 == 0 && game != nullptr)
        g_menu.store(profiler::LookAtLevels(g_site, reinterpret_cast<std::uint64_t>(game)) == evr::profile::kPlaceMenu, std::memory_order_relaxed);
}

}  // namespace evr::quest::sharpmenu
