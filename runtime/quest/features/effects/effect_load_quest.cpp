#include "features/effects/effect_load_quest.h"

#include <dlfcn.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include "hook/import_hook.h"
#include "log/log.h"

namespace evr::quest::effects {
namespace {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// libr15.so, READ 2026-12-31.
constexpr char kLoad[] = "_ZN10NRadEngine21CParticleEffectNode3D4LoadENS_9CSymbol64E";
constexpr char kGet[] = "_ZN10NRadEngine16CResourceManager11GetResourceERKNS_5CPairINS_9CSymbol64ES2_EE";
constexpr char kRelease[] = "_ZN10NRadEngine16CResourceManager15ReleaseResourceEPNS_9CResourceE";
struct Code {
    u64 vaddr;
    u32 is[2];
};
constexpr Code kCode[] = {
    {0x194f874, {0x91002000, 0x52800022}},  // CParticleEffectNode3D::Load
    {0x25eef00, {0xaa0003f3, 0xaa0103f4}},  // Alloc: the manager goes to x19
    {0x25ef034, {0x97a3dca7, 0x52800101}},  // its call of Load, and what follows
    {0x2542614, {0xd100c3ff, 0xa90153f5}},  // CResourceManager::GetResource
};
constexpr u64 kAllocReturn = 0x25ef038;       // +0xc is where Alloc goes after an error: it frees the effect and returns none
constexpr u64 kManagerAt = 0x376ed60;         // the resource manager's address, as CResourceLoader::LoadResource takes it
constexpr u64 kEffectTypeAt = 0x2c61d98;      // the type CGParticleEffect::Load asks for
constexpr std::size_t kState = 0x60, kLock = 0x10;
constexpr u32 kIsLoaded = 4;

LoadGame g_load;
std::atomic<bool> g_loading{false};
std::atomic<int> g_logLeft{20};
u64 g_bias = 0;
void* (*g_get)(void* manager, const u64* typeAndName) = nullptr;
void (*g_release)(void* manager, void* resource) = nullptr;

u64 NowMs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<u64>(t.tv_sec) * 1000 + static_cast<u64>(t.tv_nsec) / 1000000;
}

bool Ready(u64 name) {
    void* manager = *reinterpret_cast<void**>(g_bias + kManagerAt);
    if (manager == nullptr) return false;
    const u64 key[2] = {*reinterpret_cast<const u64*>(g_bias + kEffectTypeAt), name};
    void* resource = g_get(manager, key);  // counts one more user
    if (resource == nullptr) return false;
    const bool loaded = reinterpret_cast<std::atomic<u32>*>(static_cast<u8*>(resource) + kState)->load(std::memory_order_acquire) == kIsLoaded;
    g_release(manager, resource);
    return loaded;
}

void Take(std::atomic<u32>& lock) {
    for (u32 free = 0; !lock.compare_exchange_weak(free, 1, std::memory_order_acquire); free = 0) sched_yield();
}

bool Begin() {
    const u64 until = NowMs() + g_load.waitMs;
    while (g_loading.exchange(true, std::memory_order_acquire)) {
        if (NowMs() >= until) return false;
        usleep(200);
    }
    return true;
}

}  // namespace

void SetLoadForTest(const LoadGame& g) { g_load = g; }

extern "C" Loaded EvrEffectLoadFree(u8* effect, u64 name, u8* manager, u64 returnsTo) {
    std::atomic<u32>* lock = returnsTo == g_load.allocReturn ? *reinterpret_cast<std::atomic<u32>**>(manager + kLock) : nullptr;
    // Alloc's callers hold the lock. What is loaded already does not wait for anybody.
    if (lock == nullptr || lock->load(std::memory_order_relaxed) == 0 || g_load.ready(name)) return {g_load.load(effect, name), 0};
    lock->store(0, std::memory_order_release);
    const u64 from = NowMs();
    Loaded result{0, 1};
    if (Begin()) {
        result = {g_load.load(effect, name), 0};
        g_loading.store(false, std::memory_order_release);
    }
    const u64 ms = NowMs() - from;
    Take(*lock);
    if ((result.fail != 0 || ms >= 100) && g_logLeft.load() > 0 && g_logLeft.fetch_sub(1) > 0)
        log::Log("effects: %016llx %s after %llu ms", static_cast<unsigned long long>(name),
                 result.fail != 0 ? "left out: another one was still loading" : "loaded", static_cast<unsigned long long>(ms));
    return result;
}

__attribute__((naked)) void EvrEffectLoad() {
    __asm__(
        "stp x29, x30, [sp, #-16]!\n"
        "mov x29, sp\n"
        "mov x2, x19\n"
        "mov x3, x30\n"
        "bl EvrEffectLoadFree\n"
        "ldp x29, x30, [sp], #16\n"
        "cbz x1, 1f\n"
        "add x30, x30, #12\n"
        "1: ret\n");
}

bool InstallLoad(void* lib, u64 bias) {
    void* load = dlsym(lib, kLoad);
    void* get = dlsym(lib, kGet);
    void* release = dlsym(lib, kRelease);
    bool known = load != nullptr && reinterpret_cast<u64>(load) == bias + kCode[0].vaddr && get != nullptr &&
                 reinterpret_cast<u64>(get) == bias + kCode[3].vaddr && release != nullptr;
    for (const Code& c : kCode) {
        const u32* at = reinterpret_cast<const u32*>(bias + c.vaddr);
        known = known && at[0] == c.is[0] && at[1] == c.is[1];
    }
    if (!known) {
        log::Log("effects: loading: off: the game's code differs");
        return false;
    }
    g_bias = bias;
    g_get = reinterpret_cast<decltype(g_get)>(get);
    g_release = reinterpret_cast<decltype(g_release)>(release);
    g_load.load = reinterpret_cast<decltype(g_load.load)>(load);
    g_load.ready = &Ready;
    g_load.allocReturn = bias + kAllocReturn;
    void* before = nullptr;
    const hook::Result r = hook::HookImport("libr15.so", kLoad, reinterpret_cast<void*>(&EvrEffectLoad), &before);
    if (!r.ok) {
        log::Log("effects: loading: %s", r.reason.c_str());
        return false;
    }
    log::Log("effects: loading: on: a new effect no longer holds the others up");
    return true;
}

}  // namespace evr::quest::effects
