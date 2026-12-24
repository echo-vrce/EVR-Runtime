#include "features/gameheap/gameheap_quest.h"

#include <sys/system_properties.h>
#include <sys/uio.h>
#include <unistd.h>

#include <cstdio>

#include "features/gameheap/heap_rules.h"
#include "game/switches.h"
#include "hook/import_hook.h"
#include "log/log.h"
#include "module/module.h"

namespace evr::quest::gameheap {
namespace {

using u64 = std::uint64_t;
using u32 = std::uint32_t;

// libr15 (build 4987566). android_main reads the size once, through this import, and makes the pool with it.
constexpr u64 kSizeSlot = 0x371d020, kSizeAt = 0x2b9ca90;
constexpr char kSizeName[] = "_ZN10NRadEngine20kSystemMemoryAndroidE";
constexpr u64 kAllocSlot = 0x36e9b48, kAllocAt = 0x1901b5c, kInitCommon = 0x18818cc;  // the call that counts returns there
constexpr char kAllocName[] = "_ZN10NRadEngine11CSimplePoolINS_20SGRenderTargetLayoutEjE5AllocEjPNS_10CAllocatorE";
constexpr u64 kPools = 0x3761400, kPoolStep = 0x70, kMemory = 0x38;  // seven CElephantAllocator; +0x38 its Elephant::cHeap

struct Word {
    u64 at;
    u32 code;
};
constexpr Word kSizeCode[] = {{0xf78510, 0xb0013d28}, {0xf78514, 0xf9401108}, {0xf78524, 0xf9400101}};
// InitCommon: mov w1,#512; the call; then its own fill of 512 numbers behind those in the list.
constexpr Word kPoolCode[] = {{0x18818b8, 0x52804001}, {0x18818c8, 0x97da8bfe}, {0x18818cc, 0xa942ae6a}, {0x18818d8, 0x52803f6c},
                              {0x18818e0, 0x4f00c420}, {0x18818e8, 0x91080169}, {0x1881904, 0xf120011f}, {0x1881914, 0xf9001a69},
                              {0x1901b5c, 0xd10143ff}, {0x1901c24, 0xad0002c0}, {0x1901c30, 0xf9001e75}, {0x1901c4c, 0xf9001660}};

using AllocFn = u64 (*)(void*, u32, void*);
bool g_on = false, g_done = false;
u64 g_bias = 0;
u64 g_size = 0;  // the game reads it in place of its own constant

bool ReadMem(u64 at, void* out, std::size_t n) {
    iovec l{out, n}, r{reinterpret_cast<void*>(at), n};
    return at != 0 && process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

template <std::size_t N>
bool CodeIs(const Word (&words)[N]) {
    for (const Word& w : words) {
        u32 v = 0;
        if (!ReadMem(g_bias + w.at, &v, 4) || v != w.code) return false;
    }
    return true;
}

bool SlotIs(u64 slot, u64 target) {
    u64 v = 0;
    return ReadMem(g_bias + slot, &v, 8) && v == g_bias + target;
}

u64 Alloc(void* pool, u32 count, void* allocator) {
    const auto real = reinterpret_cast<AllocFn>(g_bias + kAllocAt);
    if (reinterpret_cast<u64>(__builtin_return_address(0)) != g_bias + kInitCommon || count != kStockLayouts || pool == nullptr)
        return real(pool, count, allocator);
    const u64 r = real(pool, kLayouts, allocator);
    log::Log("gameheap: %s", AddUpperLayouts(pool) ? "1024 render target layouts" : "the layout pool is not as expected: 512, as Echo has it");
    return r;
}

}  // namespace

void Prepare(const std::string& root) { g_on = switches::Decide(root, "gameheap").stageB; }

void LibraryReady() {
    if (!g_on || g_done) return;
    module::Module m;
    if (!module::Find("libr15.so", &m)) return;  // the call for an earlier library
    g_done = true;
    g_bias = m.bias;
    u64 stock = 0;
    if (!CodeIs(kSizeCode) || !SlotIs(kSizeSlot, kSizeAt) || !ReadMem(g_bias + kSizeAt, &stock, 8) || stock != kStockSize)
        return log::Log("gameheap: off: not the known game library, or its pool is resized already");
    char device[PROP_VALUE_MAX] = "";
    __system_property_get("ro.product.device", device);
    g_size = SystemSize(device);
    void* was = nullptr;
    const hook::Result size = hook::HookImport("libr15.so", kSizeName, &g_size, &was);
    hook::Result pool{false, "unknown code"};
    if (CodeIs(kPoolCode) && SlotIs(kAllocSlot, kAllocAt))
        pool = hook::HookImport("libr15.so", kAllocName, reinterpret_cast<void*>(&Alloc), &was);
    log::Log("gameheap: the game's pool %s%s, its layouts %s%s", size.ok ? "400 -> " : "stays: ",
             size.ok ? (std::to_string(g_size >> 20) + " MB").c_str() : size.reason.c_str(), pool.ok ? "512 -> 1024" : "stay: ",
             pool.reason.c_str());
}

std::string Free(u64 bias) {
    // cHeap: +0x30 its size, +0x48 bytes in use, +0x50 blocks in use (32 bytes more each). Read, never called: the
    // game's threads own these.
    static constexpr const char* kNames[] = {"System", "Resource", "Texture", "External", "Gpu", "GpuResource", "Paged"};
    std::string out;
    for (std::size_t i = 0; i < sizeof kNames / sizeof kNames[0]; ++i) {
        u64 heap = 0, size = 0, used = 0;
        u32 blocks = 0;
        if (!ReadMem(bias + kPools + i * kPoolStep + kMemory, &heap, 8) || !ReadMem(heap + 0x30, &size, 8) ||
            !ReadMem(heap + 0x48, &used, 8) || !ReadMem(heap + 0x50, &blocks, 4)) continue;
        used += blocks * 32ull;
        if (size == 0 || size > (4ull << 30) || used > size) continue;
        char b[80];
        std::snprintf(b, sizeof b, "%s%s=%llu/%llu", out.empty() ? "" : " ", kNames[i], static_cast<unsigned long long>((size - used) >> 20),
                      static_cast<unsigned long long>(size >> 20));
        out += b;
    }
    return out;
}

}  // namespace evr::quest::gameheap
