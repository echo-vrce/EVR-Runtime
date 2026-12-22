// Adding the sharpening setting to a frame's projection layers. Pure logic over the few OpenXR 1.0 structures needed
// (their layout is fixed by the standard; the asserts repeat it for 64-bit), so the runtime needs no OpenXR headers.
#pragma once

#include <cstddef>
#include <cstdint>

namespace evr::sharpmenu {

constexpr std::int32_t kInstanceInfo = 3, kFrameEnd = 12, kProjection = 35, kLayerSettings = 1000204000;
constexpr const char* kExtension = "XR_FB_composition_layer_settings";
constexpr std::uint64_t kQualitySharpening = 0x8;

struct Base {
    std::int32_t type;
    const void* next;
};
struct InstanceInfo {
    std::int32_t type;
    const void* next;
    std::uint64_t flags;
    char application[272];
    std::uint32_t layerCount;
    const char* const* layers;
    std::uint32_t extensionCount;
    const char* const* extensions;
};
struct Projection {
    std::int32_t type;
    const void* next;
    std::uint64_t flags;
    std::uint64_t space;
    std::uint32_t viewCount;
    const void* views;
};
struct FrameEnd {
    std::int32_t type;
    const void* next;
    std::int64_t displayTime;
    std::int32_t blend;
    std::uint32_t layerCount;
    const Base* const* layers;
};
struct LayerSettings {
    std::int32_t type;
    const void* next;
    std::uint64_t flags;
};
#if UINTPTR_MAX > 0xffffffffu
static_assert(sizeof(InstanceInfo) == 328 && offsetof(InstanceInfo, extensionCount) == 312, "XrInstanceCreateInfo");
static_assert(sizeof(Projection) == 48 && offsetof(Projection, views) == 40, "XrCompositionLayerProjection");
static_assert(sizeof(FrameEnd) == 40 && offsetof(FrameEnd, layers) == 32, "XrFrameEndInfo");
static_assert(sizeof(LayerSettings) == 24, "XrCompositionLayerSettingsFB");
#endif

constexpr std::uint32_t kMaxLayers = 16;

/// A frame with the setting on each projection layer. The caller's structures are copied, never changed; `Build` gives
/// the caller's own frame back when there is nothing to add or the frame is not one this code knows.
class SharpFrame {
public:
    const FrameEnd* Build(const FrameEnd* in) {
        if (in == nullptr || in->type != kFrameEnd || in->layerCount == 0 || in->layerCount > kMaxLayers || in->layers == nullptr) return in;
        bool any = false;
        for (std::uint32_t i = 0; i < in->layerCount; ++i) {
            const Base* l = in->layers[i];
            layers_[i] = l;
            if (l == nullptr || l->type != kProjection || HasSettings(l)) continue;
            projections_[i] = *reinterpret_cast<const Projection*>(l);
            settings_[i] = {kLayerSettings, projections_[i].next, kQualitySharpening};
            projections_[i].next = &settings_[i];
            layers_[i] = reinterpret_cast<const Base*>(&projections_[i]);
            any = true;
        }
        if (!any) return in;
        frame_ = *in;
        frame_.layers = layers_;
        return &frame_;
    }

private:
    static bool HasSettings(const Base* l) {
        for (int n = 0; l != nullptr && n < 16; ++n, l = static_cast<const Base*>(l->next))
            if (l->type == kLayerSettings) return true;
        return false;
    }
    FrameEnd frame_{};
    const Base* layers_[kMaxLayers] = {};
    Projection projections_[kMaxLayers] = {};
    LayerSettings settings_[kMaxLayers] = {};
};

}  // namespace evr::sharpmenu
