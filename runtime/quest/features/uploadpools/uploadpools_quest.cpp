#include "features/uploadpools/uploadpools_quest.h"

#include <vector>

#include "game/switches.h"
#include "hook/hook.h"
#include "log/log.h"

namespace evr::quest::uploadpools {
namespace {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

// libr15 (build 4987566): CGUploader::Initialize and Shutdown; the slots; the pointer to the game's table of Vulkan functions.
constexpr u64 kInitAt = 0x18e03f8, kShutdownAt = 0x18e0998, kSlots = 0x379c8d8, kSlotStep = 0x38, kTablePtr = 0x370f360;
constexpr unsigned kCount = 32;
constexpr struct {
    u64 at;
    u32 code;
} kCode[] = {{kInitAt, 0xd10643ff},            // sub sp, sp, #0x190
             {kInitAt + 0x11c, 0x9123614a},  // add x10, x10, #0x8d8: the slots
             {kShutdownAt, 0xd10503ff},        // sub sp, sp, #0x140
             {kShutdownAt + 0x44, 0x91236108}, // add x8, x8, #0x8d8
             {kShutdownAt + 0xfc, 0x52800402}};  // mov w2, #0x20: 32 command buffers

// Six loops wait for uploads to end and keep the uploads' lock meanwhile, which a thread in the middle of an upload needs to hand it in.
// `at` is the loop's "mov w0, #which", `lock` the register with the lock's address.
struct Loop {
    u64 at;
    unsigned which, lock;
};
constexpr Loop kLoops[] = {{0x18ebf88, 1, 21},     // CGUploader::Upload, a buffer: no slot or no room is free
                           {0x18e71c8, 1, 21},     // the same for a picture
                           {0x1888958, 0x20, 20},  // CGRawInterfaceVK::DeferredFree: until none is left
                           {0x1888a6c, 0x20, 19},  // CGUploader::Flush
                           {0x1888b40, 0x20, 21},  // CGRawInterfaceVK::DeferredDestroy
                           {0x18e092c, 0x20, 20}}; // CGS::FlushGPU
constexpr u32 MovW0(unsigned v) { return 0x52800000u | v << 5; }

/// Lets the lock go, gives the others a turn, takes it again. x0, x8 and x9 are free there.
std::vector<u32> LetGo(const Loop& l) {
    return {0x889ffc1fu | l.lock << 5,  // stlr wzr, [lock]
            0xd2800f88u,                // mov x8, #124: sched_yield
            0xd4000001u,                // svc #0
            0x52800028u,                // mov w8, #1
            0x885ffc09u | l.lock << 5,  // again: ldaxr w9, [lock]
            0x35000069u,                // cbnz w9, taken
            0x8809fc08u | l.lock << 5,  // stlxr w9, w8, [lock]
            0x34000089u,                // cbz w9, done
            0xd5033f5fu,                // taken: clrex
            0xd503203fu,                // yield
            0x17fffffau,                // b again
            MovW0(l.which)};            // done: what stood there
}

// The parts of Vulkan that are needed here, as the 64-bit ABI lays them out.
struct PoolInfo {
    u32 type = 39;
    const void* next = nullptr;
    u32 flags = 3;  // transient, reset one by one: as Echo's own
    u32 family = 0;
};
struct BufferInfo {
    u32 type = 40;
    const void* next = nullptr;
    u64 pool = 0;
    u32 level = 0, count = 1;
};
using CreatePool = int (*)(u64, const PoolInfo*, const void*, u64*);
using DestroyPool = void (*)(u64, u64, const void*);
using Allocate = int (*)(u64, const BufferInfo*, u64*);

u64 g_bias = 0;
u64 g_pools[kCount] = {}, g_echo[kCount] = {};  // ours; the command buffers Echo made
bool g_split = false;
u64 (*g_init)() = nullptr;
u64 (*g_shutdown)() = nullptr;

char* Table(u64 bias) { return *reinterpret_cast<char**>(bias + kTablePtr); }
template <class F>
F Vk(u64 bias, unsigned at) { return *reinterpret_cast<F*>(Table(bias) + at); }
u64 Device(u64 bias) { return *reinterpret_cast<u64*>(Table(bias) + 0xb50); }
u64& Slot(u64 bias, unsigned i) { return *reinterpret_cast<u64*>(bias + kSlots + i * kSlotStep); }

u64 OnInit() {
    const u64 r = g_init();
    log::Log(Split(g_bias) ? "uploadpools: on: each of the 32 uploads has a command pool of its own"
                           : "uploadpools: off: no command pools to be had");
    return r;
}
u64 OnShutdown() {
    Join(g_bias);
    const u64 r = g_shutdown();
    DropPools(g_bias);
    return r;
}

}  // namespace

std::string Untangle(u64 bias) {
    for (const Loop& l : kLoops)
        if (*reinterpret_cast<const u32*>(bias + l.at) != MovW0(l.which)) return "the game's code differs";
    for (const Loop& l : kLoops)
        if (const auto r = hook::Replace(reinterpret_cast<void*>(bias + l.at), LetGo(l)); !r.ok) return r.reason;
    return "";
}

bool Split(u64 bias) {
    if (g_split || Device(bias) == 0) return g_split;
    u64 made[kCount] = {};
    bool good = true;
    for (unsigned i = 0; good && i < kCount; ++i) {
        PoolInfo p;
        p.family = *reinterpret_cast<const u32*>(Table(bias) + 0xb48);
        good = Vk<CreatePool>(bias, 0x2f8)(Device(bias), &p, nullptr, &g_pools[i]) == 0;
        if (!good) g_pools[i] = 0;
        BufferInfo b;
        b.pool = g_pools[i];
        good = good && Vk<Allocate>(bias, 0x318)(Device(bias), &b, &made[i]) == 0;
    }
    if (!good) return DropPools(bias), false;  // all or nothing: Echo's own stay
    for (unsigned i = 0; i < kCount; ++i) g_echo[i] = Slot(bias, i), Slot(bias, i) = made[i];
    return g_split = true;
}

void Join(u64 bias) {  // Echo frees its own command buffers out of its own pool
    for (unsigned i = 0; g_split && i < kCount; ++i) Slot(bias, i) = g_echo[i];
    g_split = false;
}

void DropPools(u64 bias) {  // a pool takes its command buffer with it
    for (u64& p : g_pools) {
        if (p != 0 && Device(bias) != 0) Vk<DestroyPool>(bias, 0x300)(Device(bias), p, nullptr);
        p = 0;
    }
}

void Install(u64 bias, const std::string& root) {
    if (!switches::Decide(root, "uploadpools").stageB) return log::Log("uploadpools: off (evr-off-uploadpools or evr-look-uploadpools)");
    for (const auto& c : kCode)
        if (*reinterpret_cast<const u32*>(bias + c.at) != c.code) return log::Log("uploadpools: off: the game's code differs");
    if (Slot(bias, 0) != 0) return log::Log("uploadpools: off: the game has started Vulkan already");
    const std::string why = Untangle(bias);
    log::Log(why.empty() ? "uploadpools: a thread that waits for an upload does not hold it up" : "uploadpools: the waits stay: %s", why.c_str());
    g_bias = bias;
    // Shutdown first: without Initialize's hook it changes nothing.
    hook::Result r = hook::Install(reinterpret_cast<void*>(bias + kShutdownAt), reinterpret_cast<void*>(&OnShutdown), reinterpret_cast<void**>(&g_shutdown));
    if (r.ok) r = hook::Install(reinterpret_cast<void*>(bias + kInitAt), reinterpret_cast<void*>(&OnInit), reinterpret_cast<void**>(&g_init));
    if (!r.ok) log::Log("uploadpools: off: %s", r.reason.c_str());
}

}  // namespace evr::quest::uploadpools
