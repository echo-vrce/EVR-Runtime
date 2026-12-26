#include "features/vkheap/vkheap_quest.h"

#include <cstring>

#include "features/arena/in_arena.h"
#include "features/vkheap/pool.h"
#include "game/switches.h"
#include "hook/hook.h"
#include "log/log.h"

namespace evr::quest::vkheap {
namespace {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

// libr15 (build 4987566). VkAllocator() and its many inlined copies hand Vulkan these three; the names were stripped.
constexpr u64 kAllocAt = 0x18dc8c0, kReallocAt = 0x18dc91c, kFreeAt = 0x18dc978;
constexpr struct {
    u64 at;
    u32 code;
} kCode[] = {{kAllocAt, 0xa9be53f5}, {kAllocAt + 0x50, 0xf9401903},    // ldr x3, [x8, #0x30]  CAllocator::AllocAligned
             {kAllocAt + 0x58, 0xd61f0060}, {kReallocAt, 0xa9be53f5},  // br x3
             {kReallocAt + 0x50, 0xf9400d03},                          // ldr x3, [x8, #0x18]  ReAlloc
             {kFreeAt, 0xf81e0ff4}, {kFreeAt + 0x48, 0xf9402102}};     // ldr x2, [x8, #0x40]  FreeAligned

Pool g_pool;
Calls g_echo;

}  // namespace

void* Alloc(void* user, std::size_t size, std::size_t align, int scope) {
    if (size != 0 && !arena::Here())
        if (void* p = g_pool.Take(size, align)) return p;
    return g_echo.alloc(user, size, align, scope);
}

void Free(void* user, void* memory) {
    if (g_pool.Owns(memory)) return g_pool.Give(memory);
    g_echo.free(user, memory);
}

void* Realloc(void* user, void* was, std::size_t size, std::size_t align, int scope) {
    if (was == nullptr) return Alloc(user, size, align, scope);
    if (!g_pool.Owns(was)) return g_echo.realloc(user, was, size, align, scope);
    if (size == 0) return g_pool.Give(was), nullptr;
    const std::size_t had = g_pool.Size(was);
    if (size <= had && reinterpret_cast<std::uintptr_t>(was) % align == 0) return was;
    void* p = Alloc(user, size, align, scope);
    if (p == nullptr) return nullptr;  // `was` stays, as Vulkan asks
    std::memcpy(p, was, size < had ? size : had);
    g_pool.Give(was);
    return p;
}

bool SetForTest(const Calls& calls) {
    g_echo = calls;
    return g_pool.Start();
}
bool OursForTest(const void* memory) { return g_pool.Owns(memory); }

void Install(u64 bias, const std::string& root) {
    if (!switches::Decide(root, "vkheap").stageB) return log::Log("vkheap: off (evr-off-vkheap or evr-look-vkheap)");
    for (const auto& c : kCode)
        if (*reinterpret_cast<const u32*>(bias + c.at) != c.code) return log::Log("vkheap: off: the game's code differs");
    if (!g_pool.Start()) return log::Log("vkheap: off: no room");
    // Free first: from then on a block of the pool finds its way back, and until Alloc is hooked there is none.
    const struct {
        u64 at;
        void* ours;
        void** next;
    } hooks[] = {{kFreeAt, reinterpret_cast<void*>(&Free), reinterpret_cast<void**>(&g_echo.free)},
                 {kReallocAt, reinterpret_cast<void*>(&Realloc), reinterpret_cast<void**>(&g_echo.realloc)},
                 {kAllocAt, reinterpret_cast<void*>(&Alloc), reinterpret_cast<void**>(&g_echo.alloc)}};
    for (const auto& h : hooks) {
        const hook::Result r = hook::Install(reinterpret_cast<void*>(bias + h.at), h.ours, h.next);
        if (!r.ok) return log::Log("vkheap: off: %s", r.reason.c_str());
    }
    log::Log("vkheap: on: the graphics driver's small blocks come from a pool of their own");
}

}  // namespace evr::quest::vkheap
