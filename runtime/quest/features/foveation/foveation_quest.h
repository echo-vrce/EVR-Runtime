// Echo's own foveation, in Echo Arena only: what the game asks VrApi for goes to the headset through OpenXR. README.md.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::foveation {

/// Before the VrApi library starts OpenXR.
void Prepare(const std::string& root);
/// Once the VrApi library in use is loaded, after features/sharpmenu's hooks.
void HookVrapi();
/// After the libr15 identity check, before VR starts.
void Install(void* libr15);

// ---- OpenXR and VrApi, as far as they are needed here (openxr.h 1.1.63) ----
using u64 = std::uint64_t;
using u32 = std::uint32_t;
using i32 = std::int32_t;
struct InstanceInfo {  // XrInstanceCreateInfo up to its extensions
    i32 type;
    const void* next;
    u64 flags;
    unsigned char application[272];
    u32 layerCount;
    const char* const* layers;
    u32 extensionCount;
    const char* const* extensions;
};
struct SwapchainInfo {  // XrSwapchainCreateInfo
    i32 type;
    const void* next;
    u64 createFlags, usageFlags;
    std::int64_t format;
    u32 samples, width, height, faces, layers, mips;
};
struct Image {  // XrSwapchainImageVulkanKHR
    i32 type;
    void* next;
    u64 image;
};
struct MapImage {  // XrSwapchainImageFoveationVulkanFB
    i32 type;
    void* next;
    u64 image;
    u32 width, height;
};
struct SwapchainFoveation {  // XrSwapchainCreateInfoFoveationFB
    i32 type;
    const void* next;
    u64 flags;
};
struct LevelInfo {  // XrFoveationLevelProfileCreateInfoFB
    i32 type;
    void* next;
    i32 level;
    float verticalOffset;
    i32 dynamic;
};
struct ProfileInfo {  // XrFoveationProfileCreateInfoFB
    i32 type;
    const void* next;
};
struct SwapchainState {  // XrSwapchainStateFoveationFB
    i32 type;
    void* next;
    u64 flags, profile;
};
struct Calls {
    bool (*offered)(const char* extension) = nullptr;
    i32 (*createInstance)(const InstanceInfo*, u64*) = nullptr;
    i32 (*proc)(u64 instance, const char* name, void** out) = nullptr;
    i32 (*createSwapchain)(u64 session, const SwapchainInfo*, u64*) = nullptr;
    i32 (*destroySwapchain)(u64) = nullptr;
    i32 (*images)(u64 swapchain, u32 room, u32* n, Image*) = nullptr;
    i32 (*beginFrame)(u64 session, const void*) = nullptr;
    // VrApi, as libr15 calls it
    i32 (*map)(void* chain, i32 index, u64* image, u32* w, u32* h) = nullptr;
    u64 (*picture)(void* chain, i32 index) = nullptr;
    i32 (*setProperty)(const void* java, i32 property, i32 value) = nullptr;
};
void SetForTest(const Calls& calls);
i32 CreateInstance(const InstanceInfo* info, u64* instance);  // the hooks' bodies
i32 CreateSwapchain(u64 session, const SwapchainInfo* info, u64* swapchain);
i32 DestroySwapchain(u64 swapchain);
i32 Images(u64 swapchain, u32 room, u32* n, Image* images);
i32 BeginFrame(u64 session, const void* info);
i32 Map(void* chain, i32 index, u64* image, u32* w, u32* h);
i32 SetProperty(const void* java, i32 property, i32 value);

}  // namespace evr::quest::foveation
