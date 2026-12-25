#include "features/foveation/foveation_quest.h"

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

#include "features/arena/in_arena.h"
#include "game/switches.h"
#include "hook/import_hook.h"
#include "hook/openxr_users.h"
#include "log/log.h"

namespace evr::quest::foveation {
namespace {

constexpr const char* kExtensions[] = {"XR_FB_swapchain_update_state", "XR_FB_foveation", "XR_FB_foveation_configuration", "XR_FB_foveation_vulkan"};
constexpr i32 kInstanceInfo = 3, kSwapchainInfo = 9, kVulkanImage = 1000025001, kProfileInfo = 1000114000, kSwapchainFoveation = 1000114001,
              kSwapchainState = 1000114002, kLevelInfo = 1000115000, kMapImage = 1000160000;
constexpr u64 kColour = 1, kDensityMap = 2;           // XrSwapchainUsageFlags, XrSwapchainCreateFoveationFlagsFB
constexpr i32 kLevelProperty = 15, kDynamicProperty = 30;  // VRAPI_FOVEATION_LEVEL, VRAPI_DYNAMIC_FOVEATION_ENABLED
constexpr int kHighest = 3;                           // OpenXR has no VrApi level 4 ("high top")

using CreateProfileFn = i32 (*)(u64 session, const ProfileInfo*, u64* profile);
using DestroyProfileFn = i32 (*)(u64 profile);
using UpdateFn = i32 (*)(u64 swapchain, const SwapchainState*);

struct Eyes {  // one swapchain with both eyes' pictures
    u64 session = 0, swapchain = 0;
    std::vector<u64> pictures;
    std::vector<MapImage> maps;
    int level = -1, dynamic = 0;  // what the headset was last told; -1: nothing yet, so that a new map is cleared too
};

bool g_on = false, g_everywhere = false;
Calls g_call;
std::atomic<bool> g_have{false};  // the instance has the extensions and their functions
CreateProfileFn g_createProfile = nullptr;
DestroyProfileFn g_destroyProfile = nullptr;
UpdateFn g_update = nullptr;
std::atomic<int> g_level{0}, g_dynamic{0};  // as Echo asked last
std::mutex g_lock;
std::vector<Eyes> g_eyes;

bool Functions(u64 instance) {
    const auto get = [&](const char* name, auto* f) { return g_call.proc(instance, name, reinterpret_cast<void**>(f)) == 0 && *f != nullptr; };
    return get("xrCreateFoveationProfileFB", &g_createProfile) && get("xrDestroyFoveationProfileFB", &g_destroyProfile) && get("xrUpdateSwapchainFB", &g_update);
}

/// False: the headset refused.
bool Tell(Eyes* e, int level, int dynamic) {
    LevelInfo how{kLevelInfo, nullptr, level, 0.f, dynamic};
    const ProfileInfo info{kProfileInfo, &how};
    u64 profile = 0;
    i32 r = g_createProfile(e->session, &info, &profile);
    if (r >= 0) {
        const SwapchainState state{kSwapchainState, nullptr, 0, profile};
        r = g_update(e->swapchain, &state);
        g_destroyProfile(profile);
    }
    e->level = level, e->dynamic = dynamic;  // also when refused: not again every frame
    log::Log("foveation: level %d%s for %zu pictures: %d", level, dynamic != 0 ? ", as strong as the GPU needs" : "", e->pictures.size(), r);
    return r >= 0;
}

bool Hook(const char* lib, const char* symbol, void* ours, void** before) {
    const hook::Result r = hook::ChainImport(lib, symbol, ours, before);
    if (!r.ok) log::Log("foveation: %s not hooked: %s", symbol, r.reason.c_str());
    return r.ok;
}

struct ExtensionProperties {  // XrExtensionProperties
    i32 type;
    void* next;
    char name[128];
    u32 version;
};
i32 (*g_list)(const char*, u32, u32*, ExtensionProperties*) = nullptr;
bool Offered(const char* extension) {
    u32 n = 0;
    if (g_list == nullptr || g_list(nullptr, 0, &n, nullptr) != 0 || n == 0 || n > 1024) return false;
    std::vector<ExtensionProperties> all(n, ExtensionProperties{2, nullptr, {}, 0});
    if (g_list(nullptr, n, &n, all.data()) != 0) return false;
    return std::any_of(all.begin(), all.end(), [&](const ExtensionProperties& e) { return std::strncmp(e.name, extension, sizeof e.name) == 0; });
}

}  // namespace

i32 CreateInstance(const InstanceInfo* info, u64* instance) {
    if (info == nullptr || info->type != kInstanceInfo || info->extensionCount > 256) return g_call.createInstance(info, instance);
    for (const char* e : kExtensions)
        if (!g_call.offered(e)) return log::Log("foveation: off: this headset does not offer %s", e), g_call.createInstance(info, instance);
    std::vector<const char*> names(info->extensions, info->extensions + info->extensionCount);
    for (const char* e : kExtensions)
        if (std::none_of(names.begin(), names.end(), [&](const char* have) { return have != nullptr && std::strcmp(have, e) == 0; })) names.push_back(e);
    InstanceInfo more = *info;
    more.extensionCount = static_cast<u32>(names.size());
    more.extensions = names.data();
    const i32 r = g_call.createInstance(&more, instance);
    if (r < 0) return log::Log("foveation: off: OpenXR refused the extensions (%d)", r), g_call.createInstance(info, instance);
    g_have.store(Functions(*instance));
    log::Log("foveation: %s", g_have.load() ? "ready: Echo's own, in Echo Arena" : "off: OpenXR lacks a function");
    return r;
}

i32 CreateSwapchain(u64 session, const SwapchainInfo* info, u64* swapchain) {
    if (!g_have.load() || info == nullptr || info->type != kSwapchainInfo || info->layers != 2 || (info->usageFlags & kColour) == 0)
        return g_call.createSwapchain(session, info, swapchain);
    const SwapchainFoveation maps{kSwapchainFoveation, info->next, kDensityMap};
    SwapchainInfo with = *info;
    with.next = &maps;
    const i32 r = g_call.createSwapchain(session, &with, swapchain);
    if (r < 0) return log::Log("foveation: no pictures of %u x %u with it (%d)", info->width, info->height, r), g_call.createSwapchain(session, info, swapchain);
    const std::lock_guard<std::mutex> hold(g_lock);
    Eyes e;
    e.session = session, e.swapchain = *swapchain;
    g_eyes.push_back(std::move(e));
    return r;
}

i32 DestroySwapchain(u64 swapchain) {
    {
        const std::lock_guard<std::mutex> hold(g_lock);
        g_eyes.erase(std::remove_if(g_eyes.begin(), g_eyes.end(), [&](const Eyes& e) { return e.swapchain == swapchain; }), g_eyes.end());
    }
    return g_call.destroySwapchain(swapchain);
}

i32 Images(u64 swapchain, u32 room, u32* n, Image* images) {
    const std::lock_guard<std::mutex> hold(g_lock);
    const auto e = std::find_if(g_eyes.begin(), g_eyes.end(), [&](const Eyes& x) { return x.swapchain == swapchain; });
    if (e == g_eyes.end() || room == 0 || room > 16 || images == nullptr || images[0].type != kVulkanImage) return g_call.images(swapchain, room, n, images);
    std::vector<MapImage> maps(room);
    std::vector<void*> next(room);
    for (u32 i = 0; i < room; ++i) maps[i] = {kMapImage, images[i].next, 0, 0, 0}, next[i] = images[i].next, images[i].next = &maps[i];
    const i32 r = g_call.images(swapchain, room, n, images);
    for (u32 i = 0; i < room; ++i) images[i].next = next[i];
    if (r < 0 || n == nullptr || *n > room) return r;
    e->pictures.clear();
    for (u32 i = 0; i < *n; ++i) e->pictures.push_back(images[i].image);
    maps.resize(*n);
    const bool all = !maps.empty() && std::all_of(maps.begin(), maps.end(), [](const MapImage& m) { return m.image != 0 && m.width != 0 && m.height != 0; });
    if (all) e->maps = std::move(maps);
    log::Log("foveation: %u pictures, %s", *n, all ? "each with the headset's own map" : "no maps from the headset");
    return r;
}

i32 Map(void* chain, i32 index, u64* image, u32* w, u32* h) {
    const i32 r = g_call.map(chain, index, image, w, h);
    const u64 picture = g_have.load() ? g_call.picture(chain, index) : 0;
    if (picture == 0 || image == nullptr || w == nullptr || h == nullptr) return r;
    const std::lock_guard<std::mutex> hold(g_lock);
    for (const Eyes& e : g_eyes)
        for (std::size_t i = 0; i < e.maps.size(); ++i)
            if (e.pictures[i] == picture) return *image = e.maps[i].image, *w = e.maps[i].width, *h = e.maps[i].height, 0;
    return r;
}

i32 SetProperty(const void* java, i32 property, i32 value) {
    if (property == kLevelProperty && g_level.exchange(value) != value) log::Log("foveation: Echo asks for level %d", value);
    if (property == kDynamicProperty) g_dynamic.store(value != 0 ? 1 : 0);
    return g_call.setProperty(java, property, value);
}

i32 BeginFrame(u64 session, const void* info) {  // on the thread that uses the pictures, before this frame's are taken
    if (g_have.load(std::memory_order_relaxed)) {
        const int level = g_everywhere ? kHighest : arena::Here() ? std::clamp(g_level.load(std::memory_order_relaxed), 0, kHighest) : 0;
        const int dynamic = level != 0 && !g_everywhere ? g_dynamic.load(std::memory_order_relaxed) : 0;
        const std::lock_guard<std::mutex> hold(g_lock);
        for (Eyes& e : g_eyes)
            if (e.session == session && !e.maps.empty() && (e.level != level || e.dynamic != dynamic)) Tell(&e, level, dynamic);
    }
    return g_call.beginFrame(session, info);
}

void SetForTest(const Calls& calls) {
    g_call = calls;
    g_on = true, g_have = false, g_level = 0, g_dynamic = 0;
    g_eyes.clear();
}

void Prepare(const std::string& root) {
    g_on = switches::Decide(root, "foveation").stageB;
    g_everywhere = access((root + "/evr-test-foveation").c_str(), F_OK) == 0;
    log::Log("foveation: %s", !g_on ? "off (evr-off-foveation or evr-look-foveation)" : g_everywhere ? "TEST: at its strongest everywhere (evr-test-foveation)" : "on");
}

void HookVrapi() {
    if (!g_on) return;
    void* xr = dlopen("libopenxr_loader.so", RTLD_NOW | RTLD_NOLOAD);
    if (xr == nullptr) return log::Log("foveation: off: no OpenXR loader in this process");
    const auto get = [&](const char* name, auto* f) { return *f = reinterpret_cast<std::decay_t<decltype(*f)>>(dlsym(xr, name)), *f != nullptr; };
    // The hooks call these until each has the function that stood before it.
    if (g_call.proc == nullptr) {
        g_call.offered = &Offered;
        if (!get("xrEnumerateInstanceExtensionProperties", &g_list) || !get("xrCreateInstance", &g_call.createInstance) ||
            !get("xrCreateSwapchain", &g_call.createSwapchain) || !get("xrDestroySwapchain", &g_call.destroySwapchain) ||
            !get("xrEnumerateSwapchainImages", &g_call.images) || !get("xrBeginFrame", &g_call.beginFrame) || !get("xrGetInstanceProcAddr", &g_call.proc)) {
            g_call.proc = nullptr;
            return log::Log("foveation: off: the OpenXR loader lacks a function");
        }
    }
    static bool done = false;
    if (done) return;  // the loader calls again when more libraries are in; one library runs on OpenXR
    for (const std::string& lib : hook::VrapiLibraries()) {
        void* before = nullptr;
        const char* l = lib.c_str();
        if (!hook::ChainImport(l, "xrBeginFrame", reinterpret_cast<void*>(&BeginFrame), &before).ok) continue;  // it only passes calls on
        done = true;
        g_call.beginFrame = reinterpret_cast<decltype(g_call.beginFrame)>(before);
        // The one that turns it all on goes last: without it the others pass every call on.
        if (Hook(l, "xrDestroySwapchain", reinterpret_cast<void*>(&DestroySwapchain), &before)) g_call.destroySwapchain = reinterpret_cast<decltype(g_call.destroySwapchain)>(before);
        else return;
        if (Hook(l, "xrEnumerateSwapchainImages", reinterpret_cast<void*>(&Images), &before)) g_call.images = reinterpret_cast<decltype(g_call.images)>(before);
        else return;
        if (Hook(l, "xrCreateSwapchain", reinterpret_cast<void*>(&CreateSwapchain), &before)) g_call.createSwapchain = reinterpret_cast<decltype(g_call.createSwapchain)>(before);
        else return;
        if (Hook(l, "xrCreateInstance", reinterpret_cast<void*>(&CreateInstance), &before)) g_call.createInstance = reinterpret_cast<decltype(g_call.createInstance)>(before);
        return;
    }
}

void Install(void* libr15) {
    if (!g_on) return;
    constexpr const char* kMap = "vrapi_GetTextureSwapChainBufferFoveationVulkan";
    constexpr const char* kSet = "vrapi_SetPropertyInt";
    g_call.picture = reinterpret_cast<decltype(g_call.picture)>(dlsym(libr15, "vrapi_GetTextureSwapChainBufferVulkan"));
    g_call.map = reinterpret_cast<decltype(g_call.map)>(dlsym(libr15, kMap));
    g_call.setProperty = reinterpret_cast<decltype(g_call.setProperty)>(dlsym(libr15, kSet));
    if (g_call.picture == nullptr || g_call.map == nullptr || g_call.setProperty == nullptr) return log::Log("foveation: off: a VrApi function is missing");
    void* before = nullptr;
    if (!Hook("libr15.so", kSet, reinterpret_cast<void*>(&SetProperty), &before)) return;
    g_call.setProperty = reinterpret_cast<decltype(g_call.setProperty)>(before);
    if (!Hook("libr15.so", kMap, reinterpret_cast<void*>(&Map), &before)) return;
    g_call.map = reinterpret_cast<decltype(g_call.map)>(before);
}

}  // namespace evr::quest::foveation
