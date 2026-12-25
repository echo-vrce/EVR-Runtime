// foveation_quest.cpp on a stand-in for the headset's OpenXR and for the VrApi library.
#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "features/arena/in_arena.h"
#include "features/foveation/foveation_quest.h"

using namespace evr::quest;
using namespace evr::quest::foveation;

namespace {
struct Told {
    u64 swapchain;
    int level, dynamic;
    bool operator==(const Told& o) const { return swapchain == o.swapchain && level == o.level && dynamic == o.dynamic; }
};
std::vector<Told> g_told;
std::vector<std::string> g_extensions;
std::map<u64, LevelInfo> g_profiles;
std::string g_lacks;
bool g_refuseInstance = false, g_refuseSwapchain = false, g_noMaps = false;
int g_frames = 0;
u64 g_nextChain = 100;
std::map<u64, bool> g_chains;  // with foveation?

i32 NewProfile(u64, const ProfileInfo* i, u64* out) {
    EXPECT_EQ(i->type, 1000114000);
    *out = 1000 + g_profiles.size();
    g_profiles[*out] = *static_cast<const LevelInfo*>(i->next);
    return 0;
}
i32 EndProfile(u64) { return 0; }
i32 Update(u64 chain, const SwapchainState* s) {
    EXPECT_TRUE(s->type == 1000114002 && g_chains.at(chain));
    const LevelInfo& l = g_profiles.at(s->profile);
    EXPECT_EQ(l.type, 1000115000);
    g_told.push_back({chain, l.level, l.dynamic});
    return 0;
}
Calls Stand() {
    Calls c;
    c.offered = [](const char* e) { return g_lacks != e; };
    c.createInstance = [](const InstanceInfo* i, u64* out) -> i32 {
        if (g_refuseInstance && i->extensionCount > 1) return -9;
        g_extensions.assign(i->extensions, i->extensions + i->extensionCount);
        return *out = 7, 0;
    };
    c.proc = [](u64, const char* n, void** out) -> i32 {
        *out = std::strcmp(n, "xrCreateFoveationProfileFB") == 0    ? reinterpret_cast<void*>(&NewProfile)
               : std::strcmp(n, "xrDestroyFoveationProfileFB") == 0 ? reinterpret_cast<void*>(&EndProfile)
               : std::strcmp(n, "xrUpdateSwapchainFB") == 0         ? reinterpret_cast<void*>(&Update)
                                                                    : nullptr;
        return *out == nullptr ? -7 : 0;
    };
    c.createSwapchain = [](u64, const SwapchainInfo* i, u64* out) -> i32 {
        const auto* f = static_cast<const SwapchainFoveation*>(i->next);
        if (f != nullptr && g_refuseSwapchain) return -1;
        if (f != nullptr) EXPECT_TRUE(f->type == 1000114001 && f->flags == 2 && f->next == nullptr);
        *out = g_nextChain++;
        g_chains[*out] = f != nullptr;
        return 0;
    };
    c.destroySwapchain = [](u64 s) -> i32 { return g_chains.erase(s), 0; };
    c.images = [](u64 s, u32 room, u32* n, Image* im) -> i32 {
        *n = 3;
        for (u32 i = 0; i < room; ++i) {
            im[i].image = s * 10 + i;
            auto* m = static_cast<MapImage*>(im[i].next);
            if (m == nullptr || g_noMaps) continue;
            EXPECT_EQ(m->type, 1000160000);
            m->image = s * 1000 + i, m->width = 75, m->height = 81;
        }
        return 0;
    };
    c.beginFrame = [](u64, const void*) -> i32 { return ++g_frames, 0; };
    c.map = [](void*, i32, u64* i, u32* w, u32* h) -> i32 { return *i = 5, *w = 1, *h = 2, 0; };  // the library's own, full density
    c.picture = [](void* chain, i32 i) -> u64 { return reinterpret_cast<u64>(chain) * 10 + static_cast<u64>(i); };
    c.setProperty = [](const void*, i32, i32) -> i32 { return 0; };
    return c;
}
struct Foveation : testing::Test {
    void SetUp() override {
        g_told.clear(), g_chains.clear(), g_lacks.clear();
        g_refuseInstance = g_refuseSwapchain = g_noMaps = false;
        arena::g_inArena = false;
        SetForTest(Stand());
    }
    static void Instance() {
        const char* own[] = {"XR_KHR_vulkan_enable"};
        InstanceInfo i{};
        i.type = 3, i.extensionCount = 1, i.extensions = own;
        u64 instance = 0;
        EXPECT_EQ(CreateInstance(&i, &instance), 0);
        EXPECT_EQ(instance, 7u);
    }
    static u64 Eyes(u32 layers = 2) {
        SwapchainInfo i{9, nullptr, 0, 1 | 0x20, 43, 1, 2376, 2568, 1, layers, 1};
        u64 s = 0;
        EXPECT_EQ(CreateSwapchain(42, &i, &s), 0);
        u32 n = 0;
        EXPECT_EQ(Images(s, 0, &n, nullptr), 0);
        std::vector<Image> im(n, Image{1000025001, nullptr, 0});
        EXPECT_EQ(Images(s, n, &n, im.data()), 0);
        for (const Image& x : im) EXPECT_EQ(x.next, nullptr);
        EXPECT_EQ(im[2].image, s * 10 + 2);
        return s;
    }
    static u64 MapOf(u64 s, i32 i) {
        u64 image = 0;
        u32 w = 0, h = 0;
        EXPECT_EQ(Map(reinterpret_cast<void*>(s), i, &image, &w, &h), 0);
        return image;
    }
};
}  // namespace

TEST_F(Foveation, EchosOwnInArenaOnly) {
    static_assert(offsetof(InstanceInfo, extensionCount) == 312 && sizeof(InstanceInfo) == 328 && sizeof(SwapchainInfo) == 64);
    Instance();
    EXPECT_EQ(g_extensions.size(), 5u);
    SetProperty(nullptr, 15, 0), SetProperty(nullptr, 30, 1);
    const u64 s = Eyes();
    EXPECT_EQ(MapOf(s, 1), s * 1000 + 1);  // the headset's
    SetProperty(nullptr, 15, 4);           // a match in one of EchoCombat's maps
    BeginFrame(42, nullptr), BeginFrame(42, nullptr);
    EXPECT_EQ(g_told, (std::vector<Told>{{s, 0, 0}}));  // told once that there is none
    arena::g_inArena = true;
    BeginFrame(42, nullptr), BeginFrame(42, nullptr);
    SetProperty(nullptr, 15, 0);  // paused, as Echo does
    BeginFrame(42, nullptr);
    SetProperty(nullptr, 15, 4);
    BeginFrame(42, nullptr);
    arena::g_inArena = false;  // the lobby
    BeginFrame(42, nullptr), BeginFrame(42, nullptr);
    EXPECT_EQ(g_told, (std::vector<Told>{{s, 0, 0}, {s, 3, 1}, {s, 0, 0}, {s, 3, 1}, {s, 0, 0}}));
}

TEST_F(Foveation, NewPicturesAreToldAgain) {
    Instance();
    arena::g_inArena = true;
    SetProperty(nullptr, 15, 4), SetProperty(nullptr, 30, 1);
    const u64 a = Eyes();
    BeginFrame(42, nullptr);
    DestroySwapchain(a);
    const u64 b = Eyes();  // another resolution picked
    BeginFrame(42, nullptr);
    BeginFrame(43, nullptr);  // not its session
    EXPECT_EQ(g_told, (std::vector<Told>{{a, 3, 1}, {b, 3, 1}}));
    EXPECT_EQ(MapOf(a, 0), 5u);
}

TEST_F(Foveation, AnythingMissingLeavesItAsItWas) {
    g_lacks = "XR_FB_foveation_vulkan";
    Instance();
    EXPECT_EQ(g_extensions.size(), 1u);
    EXPECT_EQ(MapOf(Eyes(), 0), 5u);

    g_lacks.clear(), g_refuseInstance = true;
    Instance();
    EXPECT_EQ(MapOf(Eyes(), 0), 5u);

    g_refuseInstance = false, g_refuseSwapchain = true;
    Instance();
    const u64 s = Eyes();
    EXPECT_FALSE(g_chains.at(s));
    EXPECT_EQ(MapOf(s, 0), 5u);

    g_refuseSwapchain = false, g_noMaps = true;
    EXPECT_EQ(MapOf(Eyes(), 0), 5u);
    g_noMaps = false;
    EXPECT_EQ(MapOf(Eyes(1), 0), 5u);  // a flat picture, not the eyes
    arena::g_inArena = true;
    SetProperty(nullptr, 15, 4);
    BeginFrame(42, nullptr);
    EXPECT_TRUE(g_told.empty());
}
