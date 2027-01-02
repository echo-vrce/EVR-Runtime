// The effect hooks on stand-ins of the game's effect, component system and script node.
#include <gtest/gtest.h>

#include <unistd.h>

#include <cstring>

#include "features/effects/effects_quest.h"

using namespace evr::quest::effects;

namespace {
using u8 = std::uint8_t;
using u64 = std::uint64_t;

int g_updates, g_transform, g_model, g_unloads;
bool g_live, g_found;
void* g_vtable[0x1d8 / 8];
struct {
    void** vtable = g_vtable;
} g_system;
u8* g_attachTo;

int IsLive(void* system, std::uint32_t handle) {
    EXPECT_EQ(system, &g_system);
    EXPECT_EQ(handle, 0x12345678u);
    return g_live;
}
void Find(void* target) {
    *reinterpret_cast<void**>(static_cast<u8*>(target) + 0x40) = g_found ? &g_system : nullptr;
    *reinterpret_cast<std::uint32_t*>(static_cast<u8*>(target) + 0x48) = 0x12345678u;
}
void Attach(u8*, const void*) {
    if (g_attachTo) g_attachTo[0x3a4] = 2;
}

struct Effect {
    alignas(16) u8 b[0x400] = {};
    u64& At(std::size_t o) { return *reinterpret_cast<u64*>(b + o); }
};

struct Effects : testing::Test {
    Effect e;
    void SetUp() override {
        g_updates = g_transform = g_model = g_unloads = 0, g_live = g_found = true, g_attachTo = nullptr;
        g_vtable[0x1d0 / 8] = reinterpret_cast<void*>(&IsLive);
        Game g;
        g.update = [](u8*, float dt) { ++g_updates; EXPECT_EQ(dt, 0.5f); };
        g.unload = [](u8*) { ++g_unloads; return 5u; };
        g.createAttach = g.spawnAttach = &Attach;
        g.findTransform = [](void* t) { ++g_transform, Find(t); };
        g.findModel = [](void* t) { ++g_model, Find(t); };
        SetForTest(g);
        e.b[0x3a4] = 1, e.b[0x3a5] = 1, e.At(0) = 1, e.At(0x350) = 1;
    }
};

TEST_F(Effects, FollowingItsActorPlays) {
    Update(e.b, 0.5f);
    e.b[0x3a4] = 3;
    Update(e.b, 0.5f);
    EXPECT_EQ(g_updates, 2);
    EXPECT_EQ(g_transform, 1);
    EXPECT_EQ(g_model, 1);
    EXPECT_EQ(e.b[0x3a5], 1);
}
TEST_F(Effects, FollowingNothingPlaysUnasked) {
    e.b[0x3a4] = 0, e.At(0x350) = 0;
    Update(e.b, 0.5f);
    EXPECT_EQ(g_updates, 1);
    EXPECT_EQ(g_transform + g_model, 0);
}
TEST_F(Effects, LeftOverFromAnotherLevelIsRemoved) {
    g_found = false, e.At(0) = 0;
    Update(e.b, 0.5f);
    EXPECT_EQ(g_updates, 0);
    EXPECT_EQ(e.b[0x3a5], 2);
}
TEST_F(Effects, HeldByAScriptItWaitsUnseenThenGoes) {
    g_live = false;
    Update(e.b, 0.5f);
    EXPECT_EQ(e.b[0x3a5], 1);
    usleep(300000);
    Update(e.b, 0.5f);
    EXPECT_EQ(e.b[0x3a5], 2);
    EXPECT_EQ(g_updates, 0);
}
TEST_F(Effects, MadeWithoutItsActorIsNeverSeen) {
    Effect node, data;
    node.At(0x10) = reinterpret_cast<u64>(e.b);
    std::memset(data.b, 0xff, sizeof data.b);
    data.b[0xc] = 0, data.At(0x40) = data.At(0x48) = 7;
    e.b[0x3a4] = 0;
    CreateAttach(node.b, data.b);
    e.b[0x3a5] = 0;  // the node writes the mode after it
    Update(e.b, 0.5f);
    EXPECT_EQ(g_updates, 0);
    EXPECT_EQ(e.b[0x3a5], 2);
}
TEST_F(Effects, AttachedOrPlacedInTheWorldIsLeftAlone) {
    Effect node, data;
    node.At(0x10) = reinterpret_cast<u64>(e.b);
    std::memset(data.b, 0xff, sizeof data.b);
    e.b[0x3a4] = 0;
    CreateAttach(node.b, data.b), SpawnAttach(node.b, data.b);  // no actor named
    EXPECT_EQ(e.b[0x3a4], 0);
    data.At(0x20) = 7, std::memset(data.b + 0x1c, 0, 4), g_attachTo = e.b;
    SpawnAttach(node.b, data.b);
    EXPECT_EQ(e.b[0x3a4], 2);
    EXPECT_EQ(e.At(0x350), 1u);
    node.At(0x10) = 0, g_attachTo = nullptr;
    SpawnAttach(node.b, data.b);  // the game made none
}
TEST_F(Effects, FreedWithoutItsScriptsLostMemory) {
    Effect good;
    good.At(0) = ~0ull, good.At(8) = reinterpret_cast<u64>(e.b);  // the player's crash of 2026-12-29
    e.At(0) = reinterpret_cast<u64>(good.b);
    EXPECT_EQ(Unload(e.b), 5u);  // the game asks for its answer
    EXPECT_EQ(e.At(0), reinterpret_cast<u64>(good.b));
    EXPECT_EQ(good.At(0), 0u);
    EXPECT_EQ(g_unloads, 1);
    e.At(0) = 0x7f0000000000;  // no memory there
    Unload(e.b);
    EXPECT_EQ(e.At(0), 0u);
    EXPECT_EQ(g_unloads, 2);
}
TEST_F(Effects, NoneInEchoArena) {
    InArena(true);
    Update(e.b, 0.5f);
    EXPECT_EQ(g_updates, 0);
    EXPECT_EQ(e.b[0x3a5], 2);
    InArena(false);
    e.b[0x3a5] = 1;
    Update(e.b, 0.5f);
    EXPECT_EQ(g_updates, 1);
    EXPECT_EQ(e.b[0x3a5], 1);
}
TEST(EffectsInstall, AnotherLibraryIsLeftAlone) { EXPECT_FALSE(Install(nullptr, 0, "/nowhere")); }
}  // namespace
