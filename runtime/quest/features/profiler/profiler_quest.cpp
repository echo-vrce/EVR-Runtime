// The profiler's Quest half: the hooks and samplers that feed profile_rules.h, and the files. README.md lists them.
//
// Threads: the game thread fills one record per pass (BeginPass) into a ring; "evr-prof" wakes once a second, reads the
// system's counters, names the causes and writes the files; "evr-vrapi" reads this process's own VrApi log lines. The
// game thread never opens a file, takes a lock or allocates here.
#include "features/profiler/profiler_quest.h"

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sched.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "crash/guard.h"
#include "features/profiler/gpu_memory.h"
#include "features/profiler/place.h"
#include "features/profiler/draw_census.h"
#include "features/profiler/profile_rules.h"
#include "features/profiler/rotated_file.h"
#include "features/profiler/sampler.h"
#include "features/profiler/stopwatch.h"
#include "game/switches.h"
#include "hook/hook.h"
#include "hook/import_hook.h"
#include "log/log.h"
#include "log/redact.h"
#include "log/tap.h"
#include "platform/platform.h"

extern char** environ;

namespace evr::quest::profiler {
namespace {

namespace R = evr::profile;
using u64 = std::uint64_t;
using u32 = std::uint32_t;
using ull = unsigned long long;
using Any = u64 (*)(u64, u64, u64, u64, u64, u64, u64, u64);
#define PROF_ARGS u64 a0, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6, u64 a7
#define PROF_PASS a0, a1, a2, a3, a4, a5, a6, a7

// ---- libr15 (4987566/4987570, build id checked by game/) ----
constexpr const char* kWriteLogV = "_ZN10NRadEngine9NWriteLog9WriteLogVENS0_9ELogLevelEyPKcSt9__va_list";
constexpr u64 kWriteLogVAt = 0xf88720;
constexpr u32 kWriteLogVFirst = 0xf81b0ffc;
constexpr const char* kScale = "_ZN10NRadEngine14CGRenderConfig19AutoResolutionScaleEv";
constexpr u64 kScaleAt = 0x184475c;
constexpr u64 kVkTable = 0x370f360;  // -> the engine's Vulkan functions, the VkDevice at +0xb50
constexpr u64 kVkDevice = 0xb50;
struct VkSlot {
    u64 at;
    const char* name;
};
enum { kWaitForFences, kQueryResults, kGraphics, kCompute, kNewBuffer, kEndBuffer, kNewImage, kEndImage, kNewMemory, kEndMemory, kVkCount };
constexpr VkSlot kVk[kVkCount] = {{0x188, "vkWaitForFences"}, {0x1d8, "vkGetQueryPoolResults"},
                                  {0x258, "vkCreateGraphicsPipelines"}, {0x260, "vkCreateComputePipelines"},
                                  // read from CGS::Initialize, which asks the driver for each by name (0x18dda00 on)
                                  {0x1e0, "vkCreateBuffer"}, {0x1e8, "vkDestroyBuffer"}, {0x200, "vkCreateImage"},
                                  {0x208, "vkDestroyImage"}, {0x100, "vkAllocateMemory"}, {0x108, "vkFreeMemory"}};
constexpr VkSlot kVkProof[] = {{0x178, "vkResetFences"}, {0x180, "vkGetFenceStatus"}, {0x248, "vkGetPipelineCacheData"}};
// Vulkan is hooked after this many passes: EchoCombat's libvrapi.so finds its own Vulkan hooks' places by the original
// pointers, so it must have been there first.
constexpr u64 kVkPass = 120;
constexpr u64 kCodeFrom = 0xf60000, kCodeTo = 0x2ba0000;  // the game's own functions, its import stubs left out

u64 g_bias = 0;
std::string (*g_poolSource)(u64) = nullptr;  // free room in the game's own memory pools
std::string g_root, g_dir;
u64 g_startNs = 0;
double Seconds(u64 ns) { return ns > g_startNs ? static_cast<double>(ns - g_startNs) / 1e9 : 0; }

// ---- what the hooks count between two passes ----
struct Side {  // nanoseconds; the game thread's own are only written by it
    std::atomic<u64> vrWait{0}, gpu{0}, pipe{0}, read{0}, log{0};
};
Side g_game, g_other;
std::atomic<u32> g_pipes{0}, g_logLines{0};
std::atomic<u64> g_readBytes{0}, g_readNsOther{0};
std::atomic<u64> g_loadStart{0};   // a level load is running since; 0 = none
std::atomic<u64> g_playerAt{0};
std::atomic<int> g_eyeW{0}, g_eyeH{0}, g_eyeLevels{0};
std::atomic<int> g_submitTid{0};
std::atomic<u64> g_clockReads{0};
std::atomic<bool> g_sampling{false};

bool OnGame() { return gettid() == g_gameTid.load(std::memory_order_relaxed); }
template <class F>
u64 Timed(std::atomic<u64> Side::*what, F&& f) {
    const u64 t = Now();
    const u64 r = f();
    const u64 ns = Now() - t;
    ((OnGame() ? g_game : g_other).*what).fetch_add(ns, std::memory_order_relaxed);
    g_clockReads.fetch_add(2, std::memory_order_relaxed);
    return r;
}

// ---- events for the log ----
struct Event {
    u64 at;
    const char* what;
    u32 ms;
};
std::mutex g_eventMutex;
std::vector<Event> g_events;  // under g_eventMutex; at most 256 a second
void Note(const char* what, u32 ms = 0) {
    std::lock_guard<std::mutex> l(g_eventMutex);
    if (g_events.size() < 256) g_events.push_back({Now(), what, ms});
}

// ---- hooks ----
void* g_vrWaitFrame = nullptr;
void* g_vrBeginFrame = nullptr;
void* g_vrSubmit = nullptr;
void* g_vrSwapchain = nullptr;
void* g_read = nullptr;
void* g_assetRead = nullptr;
void* volatile g_writeLogV = nullptr;
void* g_vk[kVkCount] = {};

u64 DWaitFrame(PROF_ARGS) {
    return Timed(&Side::vrWait, [&] { return reinterpret_cast<Any>(g_vrWaitFrame)(PROF_PASS); });
}
u64 DBeginFrame(PROF_ARGS) {
    return Timed(&Side::vrWait, [&] { return reinterpret_cast<Any>(g_vrBeginFrame)(PROF_PASS); });
}
u64 DSubmit(PROF_ARGS) {
    g_submitTid.store(gettid(), std::memory_order_relaxed);
    return Timed(&Side::gpu, [&] { return reinterpret_cast<Any>(g_vrSubmit)(PROF_PASS); });
}
u64 DSwapchain(PROF_ARGS) {  // (type, format, width, height, levels, buffers)
    const int w = static_cast<int>(a2), h = static_cast<int>(a3);
    if (w > 0 && h > 0 && w <= 8192 && h <= 8192 && h >= 512) g_eyeW = w, g_eyeH = h, g_eyeLevels = static_cast<int>(a4);
    return reinterpret_cast<Any>(g_vrSwapchain)(PROF_PASS);
}
ssize_t DRead(int fd, void* buf, size_t n) {
    const u64 r = Timed(&Side::read, [&] { return static_cast<u64>(reinterpret_cast<ssize_t (*)(int, void*, size_t)>(g_read)(fd, buf, n)); });
    if (static_cast<ssize_t>(r) > 0) g_readBytes.fetch_add(r, std::memory_order_relaxed);
    return static_cast<ssize_t>(r);
}
int DAssetRead(void* asset, void* buf, size_t n) {
    const u64 r = Timed(&Side::read, [&] {
        return static_cast<u64>(static_cast<std::int64_t>(reinterpret_cast<int (*)(void*, void*, size_t)>(g_assetRead)(asset, buf, n)));
    });
    if (static_cast<std::int64_t>(r) > 0) g_readBytes.fetch_add(r, std::memory_order_relaxed);
    return static_cast<int>(r);
}

// The kind of each format string, by its address (they are constants in the libraries), so each is read once.
constexpr std::size_t kFormats = 1024;
std::atomic<u64> g_formats[kFormats];  // address << 8 | kind; an address has 48 bits
R::LogKind KindOf(const char* fmt) {
    const u64 a = reinterpret_cast<u64>(fmt) & 0xffffffffffffull;
    std::size_t i = (a * 0x9e3779b97f4a7c15ull) >> 54;
    for (int k = 0; k < 16; ++k, i = (i + 1) % kFormats) {
        const u64 v = g_formats[i].load(std::memory_order_relaxed);
        if (v >> 8 == a) return static_cast<R::LogKind>(v & 0xff);
        if (v == 0) {
            const R::LogKind kind = R::ClassifyLog(fmt);
            u64 none = 0;
            g_formats[i].compare_exchange_strong(none, a << 8 | static_cast<u64>(kind), std::memory_order_relaxed);
            return kind;
        }
    }
    return R::ClassifyLog(fmt);
}
void OnLogLine(R::LogKind k) {
    const u64 now = Now();
    switch (k) {
        case R::LogKind::kLevelLoad: g_loadStart = now; Note("level-load"); break;
        case R::LogKind::kLevelLoaded: {
            const u64 from = g_loadStart.exchange(0);
            Note("level-loaded", from ? static_cast<u32>((now - from) / 1000000) : 0);
            break;
        }
        case R::LogKind::kLevelUnload: Note("level-unload"); break;
        case R::LogKind::kJoin: g_playerAt = now; Note("player-join"); break;
        case R::LogKind::kLeave: g_playerAt = now; Note("player-leave"); break;
        default: break;
    }
}
u64 DWriteLogV(PROF_ARGS) {  // (level, channel, format, va_list&): the format only, never the values
    void* f;
    while ((f = g_writeLogV) == nullptr) {  // Install publishes the trampoline before the patch goes live
    }
    g_logLines.fetch_add(1, std::memory_order_relaxed);
    if (a2 != 0) {
        const R::LogKind k = KindOf(reinterpret_cast<const char*>(a2));
        if (k != R::LogKind::kOther) OnLogLine(k);
    }
    return Timed(&Side::log, [&] { return reinterpret_cast<Any>(f)(PROF_PASS); });
}

u64 DFences(PROF_ARGS) {
    return Timed(&Side::gpu, [&] { return reinterpret_cast<Any>(g_vk[kWaitForFences])(PROF_PASS); });
}
u64 DQuery(PROF_ARGS) {
    return Timed(&Side::gpu, [&] { return reinterpret_cast<Any>(g_vk[kQueryResults])(PROF_PASS); });
}
u64 DGraphics(PROF_ARGS) {  // (device, cache, count, infos, allocator, out)
    g_pipes.fetch_add(static_cast<u32>(a2), std::memory_order_relaxed);
    return Timed(&Side::pipe, [&] { return reinterpret_cast<Any>(g_vk[kGraphics])(PROF_PASS); });
}
u64 DCompute(PROF_ARGS) {
    g_pipes.fetch_add(static_cast<u32>(a2), std::memory_order_relaxed);
    return Timed(&Side::pipe, [&] { return reinterpret_cast<Any>(g_vk[kCompute])(PROF_PASS); });
}

// ---- what fills the GPU's memory: everything made after the hooks went in ----
std::mutex g_memoryMutex;
R::GpuMemory g_things, g_memory;  // images and buffers; the memory they lie in, by who asked for it
PFN_vkGetImageMemoryRequirements g_imageNeeds = nullptr;
template <class F, class... A>
auto Vk(int i, A... a) { return reinterpret_cast<F>(g_vk[i])(a...); }

VkResult VKAPI_CALL DNewBuffer(VkDevice d, const VkBufferCreateInfo* c, const VkAllocationCallbacks* a, VkBuffer* out) {
    const VkResult r = Vk<PFN_vkCreateBuffer>(kNewBuffer, d, c, a, out);
    if (r != VK_SUCCESS) return r;
    char kind[80];
    const char* size = c->size >= 16u << 20 ? "16 MB or more" : c->size >= 1u << 20 ? "1 to 16 MB" : "under 1 MB";
    std::snprintf(kind, sizeof kind, "buffers of %s, usage %x", size, c->usage);
    std::lock_guard<std::mutex> l(g_memoryMutex);
    g_things.Add(reinterpret_cast<u64>(*out), kind, c->size);
    return r;
}
void VKAPI_CALL DEndBuffer(VkDevice d, VkBuffer b, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> l(g_memoryMutex);
        g_things.Remove(reinterpret_cast<u64>(b));
    }
    Vk<PFN_vkDestroyBuffer>(kEndBuffer, d, b, a);
}
bool ReadMem(u64 at, void* out, size_t n);
/// Where this thread came from in the game's code, nearest first: words of its stack that follow a call. Never
/// _Unwind_Backtrace: libr15's unwind table is damaged, and walking it ended the game in the menu (Quest 3, 2026-12-22).
int CalledFrom(u64* out, int most) {
    u64 words[512], at = reinterpret_cast<u64>(__builtin_frame_address(0)) & ~7ull;
    int n = 0;
    for (int part = 0; part < 5; ++part) {
        const u64 end = (at | 4095) + 1;
        const size_t count = (end - at) / 8;
        if (!ReadMem(at, words, count * 8)) break;
        for (size_t i = 0; i < count && n < most; ++i) {
            const u64 pc = words[i] - g_bias;
            u32 call = 0;
            if (pc < kCodeFrom || pc >= kCodeTo || pc % 4 != 0 || !ReadMem(words[i] - 4, &call, 4)) continue;
            if ((call & 0xfc000000u) == 0x94000000u || (call & 0xfffffc1fu) == 0xd63f0000u) out[n++] = pc;
        }
        at = end;
    }
    return n;
}

/// Who has the game draw a large picture for itself, once for each way and size.
void SayWhoDraws(const VkImageCreateInfo& c) {
    u64 from[16];
    const int count = CalledFrom(from, 16);
    char s[400];
    int n = std::snprintf(s, sizeof s, "%ux%u, %u layers:", c.extent.width, c.extent.height, c.arrayLayers);
    for (int i = 0; i < count && n < 370; ++i) n += std::snprintf(s + n, sizeof s - size_t(n), " %llx", static_cast<ull>(from[i]));
    static std::vector<std::string> said;
    static std::mutex m;
    std::lock_guard<std::mutex> l(m);
    if (said.size() >= 24 || std::find(said.begin(), said.end(), s) != said.end()) return;
    said.push_back(s);
    log::Log("profiler: a picture the game draws, %s", s);
}

VkResult VKAPI_CALL DNewImage(VkDevice d, const VkImageCreateInfo* c, const VkAllocationCallbacks* a, VkImage* out) {
    const VkResult r = Vk<PFN_vkCreateImage>(kNewImage, d, c, a, out);
    if (r != VK_SUCCESS || g_imageNeeds == nullptr) return r;
    VkMemoryRequirements need{};
    g_imageNeeds(d, *out, &need);
    if ((c->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0 && c->mipLevels > 1 && need.size >= 1u << 20) SayWhoDraws(*c);
    char kind[120];
    std::snprintf(kind, sizeof kind, "images %ux%ux%u, %u layers, %u mips, format %d, %d samples, usage %x", c->extent.width, c->extent.height,
                  c->extent.depth, c->arrayLayers, c->mipLevels, c->format, c->samples, c->usage);
    std::lock_guard<std::mutex> l(g_memoryMutex);
    g_things.Add(reinterpret_cast<u64>(*out), kind, need.size);
    return r;
}
void VKAPI_CALL DEndImage(VkDevice d, VkImage i, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> l(g_memoryMutex);
        g_things.Remove(reinterpret_cast<u64>(i));
    }
    Vk<PFN_vkDestroyImage>(kEndImage, d, i, a);
}
VkResult VKAPI_CALL DNewMemory(VkDevice d, const VkMemoryAllocateInfo* c, const VkAllocationCallbacks* a, VkDeviceMemory* out) {
    const VkResult r = Vk<PFN_vkAllocateMemory>(kNewMemory, d, c, a, out);
    if (r != VK_SUCCESS) return r;
    char kind[80];
    std::snprintf(kind, sizeof kind, "memory of type %u, asked for at libr15+0x%llx", c->memoryTypeIndex,
                  static_cast<ull>(reinterpret_cast<u64>(__builtin_return_address(0)) - g_bias));
    std::lock_guard<std::mutex> l(g_memoryMutex);
    g_memory.Add(reinterpret_cast<u64>(*out), kind, c->allocationSize);
    return r;
}
void VKAPI_CALL DEndMemory(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks* a) {
    {
        std::lock_guard<std::mutex> l(g_memoryMutex);
        g_memory.Remove(reinterpret_cast<u64>(m));
    }
    Vk<PFN_vkFreeMemory>(kEndMemory, d, m, a);
}
/// What the lobby's load goes with: the other players the game moves, and the bodies its physics holds together, a frame.
std::atomic<u32> g_players{0}, g_bodies{0};
void* g_remoteBody = nullptr;
void* g_holdBody = nullptr;
void DRemoteBody(void* players, u64 which, u32 a) {
    g_players.fetch_add(1, std::memory_order_relaxed);
    reinterpret_cast<void (*)(void*, u64, u32)>(g_remoteBody)(players, which, a);
}
void DHoldBody(void* body) {
    g_bodies.fetch_add(1, std::memory_order_relaxed);
    reinterpret_cast<void (*)(void*)>(g_holdBody)(body);
}

/// Again whenever the sum has moved by 64 MB.
std::string MemoryReport(double at) {
    static u64 last = 0;  // the writer's thread only
    std::lock_guard<std::mutex> l(g_memoryMutex);
    const u64 now = g_memory.Total() + g_things.Total();
    if ((now > last ? now - last : last - now) < 64u << 20) return "";
    last = now;
    char head[160];
    std::snprintf(head, sizeof head, "G t=%.1f since the menu: memory %.0f MB; images and buffers %.0f MB\n", at,
                  static_cast<double>(g_memory.Total()) / 1e6, static_cast<double>(g_things.Total()) / 1e6);
    return head + g_memory.Report(6) + g_things.Report(24);
}

void* const g_vkOurs[kVkCount] = {reinterpret_cast<void*>(DFences), reinterpret_cast<void*>(DQuery),
                                  reinterpret_cast<void*>(DGraphics), reinterpret_cast<void*>(DCompute),
                                  reinterpret_cast<void*>(DNewBuffer), reinterpret_cast<void*>(DEndBuffer),
                                  reinterpret_cast<void*>(DNewImage), reinterpret_cast<void*>(DEndImage),
                                  reinterpret_cast<void*>(DNewMemory), reinterpret_cast<void*>(DEndMemory)};

bool ReadMem(u64 at, void* out, size_t n) {
    iovec l{out, n}, r{reinterpret_cast<void*>(at), n};
    return at != 0 && process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}
bool WriteMem(u64 at, const void* in, size_t n) {
    iovec l{const_cast<void*>(in), n}, r{reinterpret_cast<void*>(at), n};
    return at != 0 && process_vm_writev(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

std::string g_vkState = "not yet";
// On evr-prof. The table's layout counts as proven when three slots nobody hooks hold the driver's own functions.
/// The driver's or the loader's own code. In a slot where it is not the function asked for, it is another function,
/// not another library's hook.
bool OfVulkan(const Dl_info& have, PFN_vkVoidFunction driver, void* loader) {
    Dl_info a{}, b{};
    return driver == nullptr || loader == nullptr || dladdr(reinterpret_cast<void*>(driver), &a) == 0 || dladdr(loader, &b) == 0 ||
           have.dli_fbase == a.dli_fbase || have.dli_fbase == b.dli_fbase;
}

void HookVulkan() {
    u64 table = 0;
    VkDevice dev = VK_NULL_HANDLE;
    if (!ReadMem(g_bias + kVkTable, &table, 8) || !ReadMem(table + kVkDevice, &dev, 8) || dev == VK_NULL_HANDLE) {
        g_vkState = "no device";
        return;
    }
    void* lib = dlopen("libvulkan.so", RTLD_NOW);
    const auto get = lib ? reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(lib, "vkGetDeviceProcAddr")) : nullptr;
    const auto same = [&](const VkSlot& s, u64 have) {
        return have == reinterpret_cast<u64>(dlsym(lib, s.name)) || have == reinterpret_cast<u64>(get(dev, s.name));
    };
    for (const VkSlot& s : kVkProof) {
        u64 have = 0;
        if (get == nullptr || !ReadMem(table + s.at, &have, 8) || have == 0 || !same(s, have)) {
            g_vkState = std::string("table differs at ") + s.name;
            log::Log("profiler: Vulkan not hooked: %s", g_vkState.c_str());
            return;
        }
    }
    g_imageNeeds = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(dlsym(lib, "vkGetImageMemoryRequirements"));
    int n = 0;
    for (int i = 0; i < kVkCount; ++i) {
        u64 have = 0;
        Dl_info info{};
        // The driver's function, or another library's hook on it: code of a loaded library either way.
        if (!ReadMem(table + kVk[i].at, &have, 8) || have == 0 || dladdr(reinterpret_cast<void*>(have), &info) == 0) continue;
        if (!same(kVk[i], have) && OfVulkan(info, get(dev, kVk[i].name), dlsym(lib, kVk[i].name))) {
            log::Log("profiler: Vulkan: +0x%llx is not %s: left alone", static_cast<ull>(kVk[i].at), kVk[i].name);
            continue;
        }
        g_vk[i] = reinterpret_cast<void*>(have);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        const u64 ours = reinterpret_cast<u64>(g_vkOurs[i]);
        n += WriteMem(table + kVk[i].at, &ours, 8);
    }
    g_vkState = std::to_string(n) + " of " + std::to_string(static_cast<int>(kVkCount)) + " functions";
    log::Log("profiler: Vulkan: %s timed", g_vkState.c_str());
}

// ---- the game thread: one record per pass ----
struct Rec {
    R::Pass p;
    std::uint8_t place = 0;
    bool loading = false, player = false;
};
constexpr u32 kRing = 4096;  // 45 s at 90 passes a second
Rec g_ring[kRing];
std::atomic<u32> g_head{0}, g_tail{0}, g_lostRecs{0};
std::atomic<u64> g_lastPass{0}, g_passes{0};
std::atomic<int> g_place{R::kPlaceNone};
int (*g_view)(float*) = nullptr;  // set before Install
guard::Site g_site("ProfilerLevels");
u64 g_partNs[kPartCount];  // game thread only: each part's total at the last pass

u32 Us(u64 ns) { return static_cast<u32>(std::min<u64>(ns / 1000, 0xffffffffu)); }
u32 Take(std::atomic<u64>& v) { return Us(v.exchange(0, std::memory_order_relaxed)); }
std::uint16_t Small(u64 v) { return static_cast<std::uint16_t>(std::min<u64>(v, 0xffff)); }

}  // namespace

void BeginPass(void* game) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    static u64 last = 0, lastCpu = 0, lastRunq = 0;
    static long lastFaults = 0;
    static int schedstat = -2;
    const u64 now = Now();
    census::OnPass(now);
    timespec c{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c);
    const u64 cpu = static_cast<u64>(c.tv_sec) * 1000000000ull + static_cast<u64>(c.tv_nsec);
    rusage ru{};
    getrusage(RUSAGE_THREAD, &ru);
    if (schedstat == -2) {
        g_gameTid.store(gettid());
        schedstat = open(("/proc/self/task/" + std::to_string(gettid()) + "/schedstat").c_str(), O_RDONLY | O_CLOEXEC);
    }
    u64 runq = lastRunq;  // "<ns on a core> <ns ready but waiting> <slices>"
    char b[96];
    const ssize_t k = schedstat >= 0 ? pread(schedstat, b, sizeof b - 1, 0) : 0;
    if (k > 0) {
        b[k] = 0;
        if (const char* sp = std::strchr(b, ' ')) runq = std::strtoull(sp, nullptr, 10);
    }
    const u64 passes = g_passes.fetch_add(1, std::memory_order_relaxed);
    if (passes == kVkPass && g_sampling.load(std::memory_order_relaxed))
        g_sampling.store(Sampler::Start(g_bias + kCodeFrom, g_bias + kCodeTo, g_startNs), std::memory_order_relaxed);
    if (passes % 45 == 0 && game != nullptr) g_place.store(LookAtLevels(g_site, reinterpret_cast<u64>(game)), std::memory_order_relaxed);
    if (last != 0) {
        Rec r;
        R::Pass& p = r.p;
        p.start = last / 1000;
        p.dur = Us(now - last);
        p.cpu = Us(cpu - lastCpu);
        p.runq = Us(runq - lastRunq);
        p.vrWait = Take(g_game.vrWait);
        p.gpuWait = Take(g_game.gpu);
        p.gpuOther = Take(g_other.gpu);
        p.pipeGame = Take(g_game.pipe);
        p.pipeOther = Take(g_other.pipe);
        p.read = Take(g_game.read);
        g_readNsOther.fetch_add(g_other.read.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
        p.log = Take(g_game.log);
        g_other.log.store(0, std::memory_order_relaxed);
        p.vrOther = Take(g_other.vrWait);
        p.ours = Take(g_gameNs);
        p.pipes = Small(g_pipes.exchange(0, std::memory_order_relaxed));
        p.logLines = Small(g_logLines.exchange(0, std::memory_order_relaxed));
        p.faults = Small(static_cast<u64>(std::max(0l, ru.ru_majflt - lastFaults)));
        const int core = sched_getcpu();
        p.core = static_cast<std::uint8_t>(core < 0 ? 0 : core);
        u64 most = 0;
        for (int i = 0; i < kPartCount; ++i) {
            const u64 v = g_parts[i].ns.load(std::memory_order_relaxed);
            if (v - g_partNs[i] > most && i < kLogLines) most = v - g_partNs[i], p.oursWorst = static_cast<std::uint8_t>(i);
            g_partNs[i] = v;
        }
        const u64 load = g_loadStart.load(std::memory_order_relaxed), pl = g_playerAt.load(std::memory_order_relaxed);
        r.loading = load != 0 && now - load < 60000000000ull;
        r.player = pl != 0 && last < pl + 2000000000ull;
        r.place = static_cast<std::uint8_t>(g_place.load(std::memory_order_relaxed));
        const u32 h = g_head.load(std::memory_order_relaxed);
        if (h - g_tail.load(std::memory_order_acquire) < kRing) {
            g_ring[h % kRing] = r;
            g_head.store(h + 1, std::memory_order_release);
        } else {
            g_lostRecs.fetch_add(1, std::memory_order_relaxed);
        }
    }
    last = now, lastCpu = cpu, lastRunq = runq, lastFaults = ru.ru_majflt;
    g_lastPass.store(now, std::memory_order_relaxed);
    g_inFrame.store(true, std::memory_order_relaxed);
    g_lap = now;
    Lap(kProfiler);
}
void EndFeatures() { g_inFrame.store(false, std::memory_order_relaxed); }

namespace {

// ---- evr-vrapi: Meta's statistics line, from this process's own part of the Android log ----
std::mutex g_vrMutex;
R::VrApi g_vr;
u64 g_vrAt = 0, g_vrLines = 0;
void ReadVrApi() {
    pthread_setname_np(pthread_self(), "evr-vrapi");
    int fd[2], life[2];
    if (pipe2(fd, O_CLOEXEC) != 0) return;
    if (pipe2(life, O_CLOEXEC) != 0) {
        close(fd[0]), close(fd[1]);
        return;
    }
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t at;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, life[0], 0);
    posix_spawn_file_actions_adddup2(&fa, fd[1], 1);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_USEVFORK);  // no copy of the game's page tables
    // logcat alone would stay behind when this process ends: it only notices at its next line, and there is none. The shell
    // waits on a pipe whose other end only this process holds, and stops logcat when that end closes.
    const std::string script = "logcat --pid=" + std::to_string(getpid()) + " -v raw -T 1 -s VrApi:I & exec >/dev/null; read x; kill $!";
    const char* args[] = {"sh", "-c", script.c_str(), nullptr};
    pid_t child = -1;
    const int e = posix_spawn(&child, "/system/bin/sh", &fa, &at, const_cast<char* const*>(args), environ);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    close(fd[1]), close(life[0]);
    if (e != 0) {
        log::Log("profiler: no VrApi lines (logcat did not start, error %d)", e);
        close(fd[0]), close(life[1]);
        return;
    }
    // read(), not a FILE: a thread waiting in fgets holds that FILE's lock, and fflush(nullptr) anywhere would hang on it.
    std::string text;
    char buf[2048];
    for (;;) {
        const ssize_t n = read(fd[0], buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        text.append(buf, static_cast<size_t>(n));
        for (size_t nl; (nl = text.find('\n')) != std::string::npos; text.erase(0, nl + 1)) {
            R::VrApi v;
            if (!R::ParseVrApi(text.substr(0, nl).c_str(), &v)) continue;
            std::lock_guard<std::mutex> l(g_vrMutex);
            g_vr = v, g_vrAt = Now(), ++g_vrLines;
        }
        if (text.size() > sizeof buf) text.clear();
    }
    close(fd[0]), close(life[1]);
    waitpid(child, nullptr, 0);
}

// ---- evr-prof ----
std::mutex g_mirrorMutex;
std::string g_mirror;  // under g_mirrorMutex: lines not yet written
u64 g_mirrorDropped = 0;
void Tap(const char* tag, const char* line) {
    timespec t{};
    clock_gettime(CLOCK_REALTIME, &t);
    tm d{};
    localtime_r(&t.tv_sec, &d);
    char head[32];
    std::snprintf(head, sizeof head, "%02d:%02d:%02d.%03ld %s ", d.tm_hour, d.tm_min, d.tm_sec, t.tv_nsec / 1000000, tag);
    std::lock_guard<std::mutex> l(g_mirrorMutex);
    if (g_mirror.size() > 512 * 1024) {
        ++g_mirrorDropped;
        return;
    }
    g_mirror.append(head).append(line).append("\n");
}
std::string RedactLines(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size();) {
        std::size_t e = s.find('\n', i);
        if (e == std::string::npos) e = s.size();
        out += evr::log::Redact(s.substr(i, e - i)) + "\n";
        i = e + 1;
    }
    return out;
}

std::string Slurp(const char* path) {
    std::string s;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return s;
    char b[4096];
    for (ssize_t n; s.size() < 65536 && (n = read(fd, b, sizeof b)) > 0;) s.append(b, static_cast<size_t>(n));
    close(fd);
    return s;
}
long long Field(const std::string& s, const char* key) {  // "MemAvailable:   123 kB"
    const std::size_t i = s.find(key);
    return i == std::string::npos ? -1 : std::atoll(s.c_str() + i + std::strlen(key));
}
long long Number(const std::string& path) {
    const std::string s = Slurp(path.c_str());
    return s.empty() ? -1 : std::atoll(s.c_str());
}

struct ThreadUse {
    std::string name;
    u64 ticks = 0;
    int core = -1, percent = 0;
};
std::map<int, ThreadUse> g_threads;
u64 g_threadsAt = 0;
// Every thread's CPU share since the last call, from /proc/self/task/<tid>/stat.
void ScanThreads() {
    DIR* d = opendir("/proc/self/task");
    if (d == nullptr) return;
    const u64 now = Now();
    const double hz = static_cast<double>(sysconf(_SC_CLK_TCK)), secs = static_cast<double>(now - g_threadsAt) / 1e9;
    std::map<int, ThreadUse> next;
    while (dirent* e = readdir(d)) {
        const int tid = std::atoi(e->d_name);
        if (tid <= 0) continue;
        const std::string s = Slurp(("/proc/self/task/" + std::to_string(tid) + "/stat").c_str());
        const std::size_t a = s.find('('), z = s.rfind(')');
        if (a == std::string::npos || z == std::string::npos || z + 2 >= s.size()) continue;
        ThreadUse t;
        for (char c : s.substr(a + 1, z - a - 1)) t.name += std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' ? c : '_';
        const char* p = s.c_str() + z + 2;  // field 3; 14 and 15 are user and system time, 39 the core
        for (int f = 3; *p != 0; ++f) {
            if (f == 14 || f == 15) t.ticks += std::strtoull(p, nullptr, 10);
            if (f == 39) t.core = std::atoi(p);
            p = std::strchr(p, ' ');
            if (p == nullptr) break;
            ++p;
        }
        const auto was = g_threads.find(tid);
        if (was != g_threads.end() && g_threadsAt != 0 && secs > 0 && t.ticks >= was->second.ticks)
            t.percent = static_cast<int>(static_cast<double>(t.ticks - was->second.ticks) / hz / secs * 100 + 0.5);
        next.emplace(tid, std::move(t));
    }
    closedir(d);
    g_threads.swap(next);
    g_threadsAt = now;
}

struct System {
    long long memTotal = -1, memFree = -1, swapUsed = -1, rss = -1, procSwap = -1, diskRead = -1, diskWrite = -1;
    int coreMhz = -1, coreMaxMhz = -1, thermal = -1;
};
int Thermal() {  // 0 none .. 6 shutdown; API 30
    static void* const lib = dlopen("libandroid.so", RTLD_NOW);
    static const auto open = reinterpret_cast<void* (*)()>(lib ? dlsym(lib, "AThermal_acquireManager") : nullptr);
    static const auto status = reinterpret_cast<int (*)(void*)>(lib ? dlsym(lib, "AThermal_getCurrentThermalStatus") : nullptr);
    static void* const m = open && status ? open() : nullptr;
    return m ? status(m) : -1;
}
System ReadSystem(int core) {
    System s;
    const std::string mem = Slurp("/proc/meminfo"), st = Slurp("/proc/self/status"), io = Slurp("/proc/self/io");
    const auto mb = [](long long kb) { return kb < 0 ? -1 : kb / 1024; };
    s.memTotal = mb(Field(mem, "MemTotal:")), s.memFree = mb(Field(mem, "MemAvailable:"));
    const long long sw = Field(mem, "SwapTotal:"), sf = Field(mem, "SwapFree:");
    if (sw >= 0 && sf >= 0) s.swapUsed = mb(sw - sf);
    s.rss = mb(Field(st, "VmRSS:")), s.procSwap = mb(Field(st, "VmSwap:"));
    s.diskRead = Field(io, "read_bytes: "), s.diskWrite = Field(io, "\nwrite_bytes: ");
    const std::string f = "/sys/devices/system/cpu/cpu" + std::to_string(core) + "/cpufreq/";
    const long long now = Number(f + "scaling_cur_freq"), max = Number(f + "cpuinfo_max_freq");
    s.coreMhz = now < 0 ? -1 : static_cast<int>(now / 1000), s.coreMaxMhz = max < 0 ? -1 : static_cast<int>(max / 1000);
    s.thermal = Thermal();
    return s;
}

float RenderScale() {
    u64 slot = 0, at = 0;
    float v = -1;  // what AutoResolutionScale returns, read without a call: adrp 0x372b000, ldr [#0x140], ldr s0
    if (!ReadMem(g_bias + 0x372b140, &at, 8) || (slot = at) == 0 || !ReadMem(slot, &v, 4)) return -1;
    return v > 0 && v <= 4 ? v : -1;
}
bool g_scaleOk = false;

RotatedFile g_frames, g_runtimeLog, g_samples;
std::vector<R::Phase> g_phases;
R::Phase g_all;
std::map<int, int> g_placeCount;
u32 g_period = 13889;
double g_clockNs = 50;  // what one Now() costs, measured at the start
int g_maxVrMhz = -1;
System g_sys, g_lastSys;
std::string g_startText;

void AddF(std::string* out, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void AddF(std::string* out, const char* fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) out->append(b, std::min(static_cast<std::size_t>(n), sizeof b - 1));
}

R::Phase& PhaseFor(int place, double at) {
    if (g_phases.empty() || g_phases.back().place != place) {
        if (g_phases.size() >= 60) g_phases.erase(g_phases.begin() + 1);
        R::Phase p;
        p.place = place, p.number = ++g_placeCount[place], p.from = at;
        g_phases.push_back(p);
    }
    return g_phases.back();
}

// One second's records: the S line (totals), F lines (the three longest late frames), and the phases.
void Drain(std::string* out, const R::VrApi& vr, bool vrFresh) {
    const u32 h = g_head.load(std::memory_order_acquire);
    u32 t = g_tail.load(std::memory_order_relaxed);
    std::vector<Rec> recs;
    for (; t != h; ++t) recs.push_back(g_ring[t % kRing]);
    g_tail.store(t, std::memory_order_release);
    if (recs.empty()) return;
    if (vrFresh && vr.hz >= 60) {
        g_period = 1000000u / static_cast<u32>(vr.hz);
    } else if (!vrFresh) {
        static std::vector<u32> durs;
        for (const Rec& r : recs) durs.push_back(r.p.dur);
        if (durs.size() > 600) durs.erase(durs.begin(), durs.end() - 600);
        g_period = R::PeriodFrom(durs, g_period);
    }
    R::Context c;
    c.period = g_period;
    if (vrFresh) c.appGpuMs = vr.app;
    if (g_sys.coreMhz > 0 && g_sys.coreMaxMhz > 0) c.clockRatio = static_cast<float>(g_sys.coreMhz) / static_cast<float>(g_sys.coreMaxMhz);
    else if (vrFresh && vr.cpuMhz > 0 && g_maxVrMhz > 0) c.clockRatio = static_cast<float>(vr.cpuMhz) / static_cast<float>(g_maxVrMhz);
    struct Late {
        const Rec* r;
        R::Lost l;
    };
    std::vector<Late> late;
    R::Lost sum{};
    R::Pass all;
    u64 time = 0;
    u32 pipes = 0, faults = 0, lines = 0;
    int cores[16] = {};
    for (const Rec& r : recs) {
        c.levelLoading = r.loading, c.playerChange = r.player;
        const R::Lost l = R::Attribute(r.p, c);
        const double at = Seconds(r.p.start * 1000);
        PhaseFor(r.place, at).Add(r.p, l, at);
        g_all.Add(r.p, l, at);
        for (int i = 0; i < R::kCauseCount; ++i) sum[i] += l[i];
        if (R::LostTime(r.p, g_period) > 0) late.push_back({&r, l});
        time += r.p.dur, pipes += r.p.pipes, faults += r.p.faults, lines += r.p.logLines;
        all.cpu += r.p.cpu, all.runq += r.p.runq, all.vrWait += r.p.vrWait, all.vrOther += r.p.vrOther, all.gpuWait += r.p.gpuWait;
        all.gpuOther += r.p.gpuOther, all.pipeGame += r.p.pipeGame, all.pipeOther += r.p.pipeOther;
        all.read += r.p.read, all.log += r.p.log, all.ours += r.p.ours;
        ++cores[r.p.core % 16];
    }
    const R::Phase& ph = g_phases.back();
    const double n = static_cast<double>(recs.size());
    AddF(out, "S t=%.1f place=%s%d frames=%zu ms=%llu period=%u late=%zu", Seconds(recs.back().p.start * 1000),
         R::PlaceName(ph.place), ph.number, recs.size(), static_cast<ull>(time / 1000), g_period, late.size());
    for (int i = 0; i < R::kCauseCount; ++i)
        if (sum[i] > 0) AddF(out, " lost.%s=%u", R::CauseName(i), sum[i]);
    AddF(out, " cpu=%.0f runq=%.0f vrwait=%.0f vrwait2=%.0f gpuwait=%.0f gpuwait2=%.0f pipe=%u pipe2=%u pipes=%u read=%u log=%u loglines=%u "
         "ours=%.0f faults=%u core=%d", all.cpu / n, all.runq / n, all.vrWait / n, all.vrOther / n, all.gpuWait / n, all.gpuOther / n,
         all.pipeGame, all.pipeOther, pipes, all.read, all.log, lines, all.ours / n, faults,
         static_cast<int>(std::max_element(cores, cores + 16) - cores));
    float eye[3];
    if (const int hidden = g_view != nullptr ? g_view(eye) : -1; hidden >= 0)
        AddF(out, " at=%.1f,%.1f,%.1f hidden=%d", eye[0], eye[1], eye[2], hidden);
    AddF(out, " players=%.1f bodies=%.1f\n", g_players.exchange(0) / n, g_bodies.exchange(0) / n);
    std::sort(late.begin(), late.end(), [](const Late& a, const Late& b) { return a.r->p.dur > b.r->p.dur; });
    for (std::size_t i = 0; i < late.size() && i < 3; ++i) {
        const R::Pass& p = late[i].r->p;
        if (p.dur < g_period * 3 / 2 && i > 0) break;
        AddF(out, "F t=%.3f ms=%.1f cause=%s cpu=%u runq=%u vrwait=%u vrwait2=%u gpuwait=%u gpuwait2=%u pipe=%u pipe2=%u pipes=%u read=%u "
             "log=%u ours=%u oursworst=%s faults=%u core=%u\n", Seconds(p.start * 1000), p.dur / 1000.0,
             R::CauseName(R::Worst(late[i].l)), p.cpu, p.runq, p.vrWait, p.vrOther, p.gpuWait, p.gpuOther, p.pipeGame, p.pipeOther,
             p.pipes, p.read, p.log, p.ours, PartName(p.oursWorst), p.faults, p.core);
    }
}

std::string Summary(const R::VrApi& vr, bool vrFresh) {
    std::string s = "EVR-Runtime frame profiler. Started " + g_startText + ". Send this file and frames.log.\n";
    AddF(&s, "refresh %.0f Hz, eye buffer %dx%d with %d mip level(s), render scale %.2f\n\n", 1e6 / g_period, g_eyeW.load(),
         g_eyeH.load(), g_eyeLevels.load(), static_cast<double>(g_scaleOk ? RenderScale() : -1));
    s += "WHAT COST FRAMES, the whole run (share of the lost time)\n" + R::PhaseText(g_all) + "\nPLACE BY PLACE\n";
    for (const R::Phase& p : g_phases)
        if (p.frames > 30) s += R::PhaseText(p);
    s += "\nEVR-RUNTIME'S OWN WORK (game thread and background)\n";
    for (int i = 0; i < kPartCount; ++i) {
        const u64 n = g_parts[i].calls.load();
        if (n > 0)
            AddF(&s, "  %-10s %9llu calls %9.1f ms  %8.2f us each  longest %.2f ms\n", PartName(i), static_cast<ull>(n),
                 static_cast<double>(g_parts[i].ns.load()) / 1e6, static_cast<double>(g_parts[i].ns.load()) / 1e3 / static_cast<double>(n),
                 static_cast<double>(g_parts[i].worst.load()) / 1e6);
    }
    const double frames = static_cast<double>(std::max<u64>(1, g_all.frames));
    timespec c{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c);
    const double run = std::max(1.0, Seconds(Now()));
    const double perFrame = static_cast<double>(g_parts[kProfiler].ns.load()) / 1e3 / frames + static_cast<double>(g_clockReads.load()) * g_clockNs / 1e3 / frames;
    AddF(&s, "\nTHE PROFILER'S OWN COST\n  %.1f us a frame on the game's threads (%.2f %% of one refresh); its own thread: %.2f %% of one core\n",
         perFrame, perFrame / g_period * 100, (static_cast<double>(c.tv_sec) + static_cast<double>(c.tv_nsec) / 1e9) / run * 100);
    if (g_lostRecs > 0) AddF(&s, "  %u frames were not recorded (the ring was full)\n", g_lostRecs.load());
    s += "\nBUSIEST THREADS NOW\n";
    std::vector<const ThreadUse*> v;
    for (const auto& t : g_threads) v.push_back(&t.second);
    std::sort(v.begin(), v.end(), [](const ThreadUse* a, const ThreadUse* b) { return a->percent > b->percent; });
    for (std::size_t i = 0; i < v.size() && i < 10 && v[i]->percent > 0; ++i)
        AddF(&s, "  %3d %% %s (core %d)\n", v[i]->percent, v[i]->name.c_str(), v[i]->core);
    AddF(&s, "\nSOURCES\n  VrApi line (GPU time, levels, temperature): %s\n  Vulkan functions: %s\n  core clock: %s\n  thermal state: %s\n"
         "  time ready without a core: %s\n", vrFresh ? "yes" : "no", g_vkState.c_str(), g_sys.coreMhz > 0 ? "yes" : "from the VrApi line",
         g_sys.thermal >= 0 ? "yes" : "no", access("/proc/self/schedstat", R_OK) == 0 ? "yes" : "no");
    if (vrFresh)
        AddF(&s, "  now: app GPU %.1f ms, CPU level %d at %d MHz, GPU level %d at %d MHz, %.0f C\n", static_cast<double>(vr.app),
             vr.cpuLevel, vr.cpuMhz, vr.gpuLevel, vr.gpuMhz, static_cast<double>(vr.tempC));
    return s;
}

bool WriteWhole(const std::string& path, const std::string& s) {
    const std::string tmp = path + ".new";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0664);
    if (fd < 0) return false;
    const bool ok = write(fd, s.data(), s.size()) == static_cast<ssize_t>(s.size());
    close(fd);
    return ok && std::rename(tmp.c_str(), path.c_str()) == 0;
}

// "<start> <end> <file offset> <file name>" of everything that may run, and libr15's place first.
std::string CodeMaps() {
    std::string out;
    AddF(&out, "libr15 %llx\n", static_cast<ull>(g_bias));
    std::unique_ptr<FILE, int (*)(FILE*)> f(std::fopen("/proc/self/maps", "re"), std::fclose);
    char b[512], prot[8], path[384];
    ull from = 0, to = 0, off = 0;
    while (f && std::fgets(b, sizeof b, f.get()) != nullptr) {
        path[0] = 0;
        if (std::sscanf(b, "%llx-%llx %7s %llx %*s %*s %383s", &from, &to, prot, &off, path) < 4 || prot[2] != 'x') continue;
        const char* const name = std::strrchr(path, '/');
        AddF(&out, "%llx %llx %llx %s\n", from, to, off, name ? name + 1 : path);
    }
    return out;
}

void Second(u64 tick) {
    std::string out;
    R::VrApi vr;
    bool fresh = false;
    static u64 seen = 0;
    bool newLine = false;
    {
        std::lock_guard<std::mutex> l(g_vrMutex);
        vr = g_vr, fresh = g_vrAt != 0 && Now() - g_vrAt < 5000000000ull, newLine = g_vrLines != seen, seen = g_vrLines;
    }
    g_maxVrMhz = std::max(g_maxVrMhz, vr.cpuMhz);
    int core = 0;
    if (tick % 2 == 0) {
        ScanThreads();
        const auto g = g_threads.find(g_gameTid.load());
        if (g != g_threads.end() && g->second.core >= 0) core = g->second.core;
        g_lastSys = g_sys;
        g_sys = ReadSystem(core);
    }
    {
        std::vector<Event> ev;
        {
            std::lock_guard<std::mutex> l(g_eventMutex);
            ev.swap(g_events);
        }
        for (const Event& e : ev) AddF(&out, "E t=%.3f what=%s ms=%u\n", Seconds(e.at), e.what, e.ms);
    }
    if (fresh && newLine)
        AddF(&out, "V t=%.1f fps=%d hz=%d stale=%d app=%.2f gpu=%.2f cpu=%.2f worstcpu=%.2f cpulevel=%d gpulevel=%d cpumhz=%d gpumhz=%d "
             "temp=%.1f powersave=%d tw=%.2f\n", Seconds(Now()), vr.fps, vr.hz, vr.stale, static_cast<double>(vr.app),
             static_cast<double>(vr.gpu), static_cast<double>(vr.cpu), static_cast<double>(vr.worstCpu), vr.cpuLevel, vr.gpuLevel,
             vr.cpuMhz, vr.gpuMhz, static_cast<double>(vr.tempC), vr.powerSave, static_cast<double>(vr.timewarp));
    Drain(&out, vr, fresh);
    if (tick % 2 == 0) {
        static bool low = false;
        const bool isLow = g_sys.memFree >= 0 && g_sys.memFree < (low ? 700 : 500);
        if (isLow && !low) AddF(&out, "E t=%.3f what=low-memory ms=0\n", Seconds(Now()));
        low = isLow;
        if (g_sys.thermal != g_lastSys.thermal) AddF(&out, "E t=%.3f what=thermal-%d ms=0\n", Seconds(Now()), g_sys.thermal);
        AddF(&out, "M t=%.1f free=%lld rss=%lld swap=%lld sysswap=%lld readkb=%llu iokb=%lld writekb=%lld coremhz=%d coremax=%d thermal=%d "
             "scale=%.2f eye=%dx%d\n", Seconds(Now()), g_sys.memFree, g_sys.rss, g_sys.procSwap, g_sys.swapUsed,
             static_cast<ull>(g_readBytes.exchange(0) / 1024), g_lastSys.diskRead >= 0 ? (g_sys.diskRead - g_lastSys.diskRead) / 1024 : -1,
             g_lastSys.diskWrite >= 0 ? (g_sys.diskWrite - g_lastSys.diskWrite) / 1024 : -1, g_sys.coreMhz, g_sys.coreMaxMhz,
             g_sys.thermal, static_cast<double>(g_scaleOk ? RenderScale() : -1), g_eyeW.load(), g_eyeH.load());
        if (g_poolSource != nullptr) {
            const std::string pools = g_poolSource(g_bias);
            if (!pools.empty()) AddF(&out, "P t=%.1f %s\n", Seconds(Now()), pools.c_str());
        }
        out += MemoryReport(Seconds(Now()));
        std::vector<const ThreadUse*> v;
        for (const auto& t : g_threads)
            if (t.second.percent >= 3) v.push_back(&t.second);
        std::sort(v.begin(), v.end(), [](const ThreadUse* a, const ThreadUse* b) { return a->percent > b->percent; });
        AddF(&out, "T t=%.1f threads=%zu", Seconds(Now()), g_threads.size());
        for (std::size_t i = 0; i < v.size() && i < 8; ++i) AddF(&out, " %s:%d@%d", v[i]->name.c_str(), v[i]->percent, v[i]->core);
        const auto sub = g_threads.find(g_submitTid.load());
        if (sub != g_threads.end()) AddF(&out, " submit=%s", sub->second.name.c_str());
        out += "\n";
        u64 http = g_parts[kHttp].ns.load() / 1000000, hash = g_parts[kHash].ns.load() / 1000000;
        static u64 lastHttp = 0, lastHash = 0;
        if (http != lastHttp || hash != lastHash)
            AddF(&out, "O t=%.1f http=%llu hash=%llu\n", Seconds(Now()), static_cast<ull>(http - lastHttp), static_cast<ull>(hash - lastHash));
        lastHttp = http, lastHash = hash;
    }
    out += census::Take(Seconds(Now()));
    static u64 hung = 0;  // said while it lasts: the frame it belongs to may never end
    const u64 last = g_lastPass.load();
    if (last != 0 && last != hung && Now() - last > 2000000000ull) {
        hung = last;
        AddF(&out, "E t=%.3f what=no-frame-for-2s ms=0\n", Seconds(Now()));
    }
    g_frames.Write(out);
    if (g_sampling.load(std::memory_order_relaxed) && g_passes.load(std::memory_order_relaxed) > kVkPass) {
        const std::string s = Sampler::Take();
        if (!s.empty()) g_samples.Write(s);
        // Which library is where, for the addresses in the file; again now and then, because some load late.
        if (tick == 5 || tick % 60 == 59) WriteWhole(g_dir + "/maps.txt", CodeMaps());
    }
    std::string lines;
    {
        std::lock_guard<std::mutex> l(g_mirrorMutex);
        lines.swap(g_mirror);
        if (g_mirrorDropped > 0) lines += "(" + std::to_string(g_mirrorDropped) + " lines left out here)\n", g_mirrorDropped = 0;
    }
    if (!lines.empty()) g_runtimeLog.Write(RedactLines(lines));
    if (tick % 10 == 9 && g_all.frames > 0) WriteWhole(g_dir + "/summary.txt", Summary(vr, fresh));
}

void Loop() {
    pthread_setname_np(pthread_self(), "evr-prof");
    setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 10);
    bool vulkan = false;
    for (u64 tick = 0;; ++tick) {
        sleep(1);
        if (!vulkan && g_passes.load() >= kVkPass) vulkan = true, HookVulkan();
        Second(tick);
    }
}

bool Pinned(void* libr15, const char* mangled, u64 at) {
    return reinterpret_cast<u64>(dlsym(libr15, mangled)) == g_bias + at;
}

}  // namespace

void SetViewSource(int (*view)(float*)) { g_view = view; }
void SetPoolSource(std::string (*pools)(std::uint64_t)) { g_poolSource = pools; }

void Install(void* libr15, std::uint64_t bias, const std::string& root) {
    if (!switches::Decide(root, "profiler").stageB) return log::Log("profiler: off (no evr-on-profiler)");
    g_bias = bias, g_root = root, g_dir = root + "/profiler";
    mkdir(g_dir.c_str(), 0775);
    g_startNs = Now();
    timespec wall{};
    clock_gettime(CLOCK_REALTIME, &wall);
    tm d{};
    localtime_r(&wall.tv_sec, &d);
    char b[64];
    std::strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &d);
    g_startText = b;
    if (!g_frames.Open(g_dir, "frames", 2 * 1024 * 1024, 6) || !g_runtimeLog.Open(g_dir, "runtime", 1024 * 1024, 4))
        return log::Log("profiler: off: its folder cannot be written");
    g_sampling.store(!switches::FileIn(root, "evr-nosamples") && g_samples.Open(g_dir, "samples", 8 * 1024 * 1024, 4));
    g_frames.Write("H format=1 start=" + g_startText + "\n");
    std::rename((g_dir + "/summary.txt").c_str(), (g_dir + "/summary.previous.txt").c_str());
    {
        const u64 t = Now();
        for (int i = 0; i < 2000; ++i) (void)Now();
        g_clockNs = static_cast<double>(Now() - t) / 2000;
    }
    int n = 0;
    const auto import = [&](const char* symbol, void* to, void** orig) {
        if (switches::FileIn(root, (std::string("evr-nohook-") + symbol).c_str())) return;
        // The slot changes before HookImport hands out the old value, and the game may call at once: ours first.
        if ((*orig = dlsym(libr15, symbol)) == nullptr) return log::Log("profiler: %s not found", symbol);
        const hook::Result r = hook::HookImport("libr15.so", symbol, to, orig);
        n += r.ok;
        if (!r.ok) log::Log("profiler: %s not timed: %s", symbol, r.reason.c_str());
    };
    import("vrapi_WaitFrame", reinterpret_cast<void*>(DWaitFrame), &g_vrWaitFrame);
    import("vrapi_BeginFrame", reinterpret_cast<void*>(DBeginFrame), &g_vrBeginFrame);
    import("vrapi_SubmitFrame2", reinterpret_cast<void*>(DSubmit), &g_vrSubmit);
    import("vrapi_CreateTextureSwapChain3", reinterpret_cast<void*>(DSwapchain), &g_vrSwapchain);
    import("read", reinterpret_cast<void*>(DRead), &g_read);
    import("AAsset_read", reinterpret_cast<void*>(DAssetRead), &g_assetRead);
    if (!switches::FileIn(root, "evr-nocensus")) census::Install(libr15);
    const struct {
        const char* symbol;
        void* ours;
        void** next;
    } counted[] = {{"_ZN10NRadEngine8NRadGame18CR15RemotePlayerCS18UpdateRemoteBodyCIENS_18SCompactPoolHandleEj", reinterpret_cast<void*>(DRemoteBody), &g_remoteBody},
                   {"_ZN10NRadEngine7CPhBody28ProjectSimpleSkinConstraintsEv", reinterpret_cast<void*>(DHoldBody), &g_holdBody}};
    for (const auto& c : counted) {
        void* at = dlsym(libr15, c.symbol);
        const hook::Result r = at == nullptr ? hook::Result{false, "not found"} : hook::Install(at, c.ours, c.next);
        if (!r.ok) log::Log("profiler: not counted: %s: %s", c.symbol, r.reason.c_str());
    }
    u32 first = 0;
    // Off unless asked for: with EchoCombat's content in use the game died about 2 s into every start it was on (SIGSEGV,
    // nothing logged; Quest 3, 2026-12-22, why is not known). Without the content it is fine.
    if (Pinned(libr15, kWriteLogV, kWriteLogVAt) && ReadMem(bias + kWriteLogVAt, &first, 4) && first == kWriteLogVFirst &&
        switches::FileIn(root, "evr-hook-WriteLogV")) {
        void* const at = reinterpret_cast<void*>(bias + kWriteLogVAt);
        const hook::Result r = hook::Install(at, reinterpret_cast<void*>(DWriteLogV), const_cast<void**>(&g_writeLogV));
        hook::Info inf;
        if (r.ok && hook::GetInfo(at, &inf) && !inf.near) hook::Remove(at);
        else n += r.ok;
        if (!r.ok) log::Log("profiler: the game's log not timed: %s", r.reason.c_str());
    }
    // The end of the private log first: this start's lines so far and the last run's, a crash line included.
    log::Flush(500);
    std::string before = evr::ReadFile(evr::DataDir() + "/evr-runtime.log");
    if (before.size() > 192 * 1024) before.erase(0, before.find('\n', before.size() - 192 * 1024) + 1);
    if (!before.empty()) g_runtimeLog.Write(RedactLines(before) + "---- lines from here on belong to this run ----\n");
    g_scaleOk = Pinned(libr15, kScale, kScaleAt);
    log::g_tap.store(&Tap, std::memory_order_release);
    log::Log("profiler: on, %d of 7 hooks, one clock read costs %.0f ns, files in EVR/profiler", n, g_clockNs);
    std::thread(ReadVrApi).detach();
    std::thread(Loop).detach();
    g_on.store(true, std::memory_order_release);
}

}  // namespace evr::quest::profiler
