// The loading hook on stand-ins: Alloc's call, its lock, and the threads that stood still on the headset on 2026-12-31.
#include <gtest/gtest.h>

#include <unistd.h>

#include <atomic>
#include <thread>

#include "features/effects/effect_load_quest.h"

using namespace evr::quest::effects;
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// As Alloc: the manager in x19, the call, three instructions, then the way out after an error.
extern "C" u64 FakeAlloc(u8* manager, u8* effect, u64 name, void (*load)());
extern "C" char FakeAllocReturn[];
__asm__(
    ".text\n.globl FakeAlloc\n.type FakeAlloc,%function\nFakeAlloc:\n"
    "stp x19, x30, [sp, #-16]!\n mov x19, x0\n mov x0, x1\n mov x1, x2\n blr x3\n"
    ".globl FakeAllocReturn\nFakeAllocReturn:\n"
    "nop\n nop\n b 1f\n"
    "mov x0, #77\n"
    "1: ldp x19, x30, [sp], #16\n ret\n");

namespace {

std::atomic<u32> g_lock;
struct Manager {
    u64 a[2] = {};
    std::atomic<u32>* lock = &g_lock;
} g_manager;
std::atomic<int> g_loads, g_inside, g_most;
std::atomic<bool> g_ready, g_go;
std::atomic<u32> g_lockSeen;
u8 g_effect[16];

u32 Load(u8* effect, u64 name) {
    EXPECT_EQ(effect, g_effect);
    ++g_loads;
    const int in = ++g_inside;
    if (in > g_most) g_most = in;
    g_lockSeen = g_lock.load();
    if (name == 9)
        while (!g_go) usleep(100);  // needs another thread
    --g_inside;
    return name == 5 ? 5 : 0;
}

struct EffectLoad : testing::Test {
    LoadGame g;
    void SetUp() override {
        g_loads = g_inside = g_most = 0, g_ready = g_go = false, g_lock = 1, g_lockSeen = 7;
        g.load = &Load;
        g.ready = [](u64) { return g_ready.load(); };
        g.allocReturn = reinterpret_cast<u64>(FakeAllocReturn);
        g.waitMs = 300;
        SetLoadForTest(g);
    }
    static u64 Alloc(u64 name) { return FakeAlloc(reinterpret_cast<u8*>(&g_manager), g_effect, name, &EvrEffectLoad); }
};

TEST_F(EffectLoad, NewOneLoadsWithTheLockFreeAndHasItAfterwards) {
    EXPECT_EQ(Alloc(1), 0u);
    EXPECT_EQ(g_lockSeen, 0u);
    EXPECT_EQ(g_lock, 1u);
    EXPECT_EQ(Alloc(5), 5u);  // the game's own error
}
TEST_F(EffectLoad, LoadedOneKeepsTheLock) {
    g_ready = true;
    EXPECT_EQ(Alloc(1), 0u);
    EXPECT_EQ(g_lockSeen, 1u);
}
TEST_F(EffectLoad, OtherCallersAreLeftAlone) {
    g.allocReturn = 1;
    SetLoadForTest(g);
    EXPECT_EQ(Alloc(1), 0u);
    EXPECT_EQ(g_lockSeen, 1u);
}
TEST_F(EffectLoad, AThreadThatEndsAnEffectGetsOn) {  // the freeze: it waits for the lock, and the loading waits for it
    std::thread other([] {
        while (g_inside == 0) usleep(100);
        u32 free = 0;
        while (!g_lock.compare_exchange_weak(free, 1)) free = 0;
        g_lock = 0;
        g_go = true;
    });
    EXPECT_EQ(Alloc(9), 0u);
    other.join();
    EXPECT_EQ(g_lock, 1u);
}
TEST_F(EffectLoad, SecondLoadingGivesUpSoTheFirstCanEnd) {
    std::thread first([] {
        EXPECT_EQ(Alloc(9), 0u);
        g_lock = 0;
    });
    while (g_inside == 0) usleep(100);
    u32 free = 0;
    while (!g_lock.compare_exchange_weak(free, 1)) free = 0;
    EXPECT_EQ(Alloc(2), 77u);
    EXPECT_EQ(g_lock, 1u);
    EXPECT_EQ(g_loads, 1);
    g_lock = 0;
    g_go = true;
    first.join();
}
TEST_F(EffectLoad, ManyThreadsOneAtATime) {
    g_lock = 0;
    std::thread t[4];
    for (std::thread& x : t)
        x = std::thread([] {
            for (int i = 0; i < 2000; ++i) {
                u32 free = 0;
                while (!g_lock.compare_exchange_weak(free, 1)) free = 0;
                EXPECT_EQ(Alloc(1), 0u);
                g_lock = 0;
            }
        });
    for (std::thread& x : t) x.join();
    EXPECT_EQ(g_loads, 8000);
    EXPECT_EQ(g_most, 1);
}

}  // namespace
