#include "features/fullview/draw_once.h"

#include <dlfcn.h>

#include <atomic>
#include <cstring>
#include <mutex>

#include "hook/import_hook.h"
#include "log/log.h"

namespace evr::quest::fullview {
namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr u64 kHologram = 0x2a164eab3ceec39f;
constexpr const char* kInitMesh = "_ZN10NRadEngine6CGMesh10InitializeERKNS_10SGMeshInitE";
constexpr const char* kInitSet = "_ZN10NRadEngine13CGDrawDataSet10InitializeERKNS_14SGDrawDataInitERKNS0_18SGDrawDataSettingsE";
constexpr const char* kInitDraw = "_ZN10NRadEngine10CGDrawData10InitializeERKNS_14SGDrawDataInitE";
constexpr const char* kState = "_ZN10NRadEngine14CGRawInterface24GetDepthStencilStateDescEj";
constexpr const char* kAdd = "_ZN10NRadEngine14CGRawInterface20AddDepthStencilStateERKNS_23SGDepthStencilStateDescE";
constexpr u64 kPool = 0x379b2b8, kPoolFree = 0x30, kPoolSize = 0x84;

constexpr u64 kInitSize = 0x3d8, kInitDepth = 0x3cc;                     // SGDrawDataInit; its SGRenderStateDesc is at 0x3c8
constexpr u64 kShaders = 0x388, kMaterial = 0x8, kData = 0x70, kType = 0x1a;  // of it, to the type of the material
constexpr u16 kLastSolid = 1;                                            // 0 and 1; 10 leaves its holes to the depth draw
constexpr u64 kSetFlags = 0x72c;                                         // CGDrawDataSet
constexpr u16 kDepthDraws = 0x30;                                        // RenderCommon collects the depth draws by these alone
constexpr u32 kEqual = 2, kLessOrEqual = 3;                  // VkCompareOp

DrawOnceCalls g_call;
std::mutex g_mutex;
u32 g_from = ~0u, g_to = ~0u;  // under g_mutex: a depth state of the game's and ours for it
std::atomic<bool> g_told{false}, g_full{false};
thread_local const void* t_mesh = nullptr;
thread_local const void* t_set = nullptr;  // of the hologram, being made
thread_local bool t_changed = false;

template <class T>
T At(const void* base, u64 offset) {
    T v{};
    std::memcpy(&v, static_cast<const u8*>(base) + offset, sizeof v);
    return v;
}

bool IsHologram(const void* mesh) {
    const void* header = mesh == nullptr ? nullptr : At<const void*>(mesh, 0);
    return header != nullptr && At<u64>(header, 0) == kHologram;
}

bool IsSolid(const void* init) {
    const void* p = At<const void*>(init, kShaders);
    if (p != nullptr) p = At<const void*>(p, kMaterial);
    if (p != nullptr) p = At<const void*>(p, kData);
    return p != nullptr && At<u16>(p, kType) <= kLastSolid;
}

/// Meshes are made on loading threads. The game adds a state without a lock too, but only while it starts its render passes.
u32 StateFor(u32 is) {
    const void* pool = *g_call.pool;
    if (pool == nullptr || is >= At<u32>(pool, kPoolSize)) return ~0u;
    DepthState want;
    if (!WithoutDepthDraw(*g_call.state(is), &want)) return ~0u;
    std::lock_guard<std::mutex> hold(g_mutex);
    if (g_from == is && std::memcmp(g_call.state(g_to), &want, sizeof want) == 0) return g_to;
    if (At<u64>(pool, kPoolFree) == 0) {  // AddDepthStencilState ends the game when there is no room
        if (!g_full.exchange(true)) log::Log("fullview: the hologram is drawn twice: no room for a depth state");
        return ~0u;
    }
    g_to = g_call.add(want), g_from = is;
    return g_to;
}

}  // namespace

bool WithoutDepthDraw(const DepthState& is, DepthState* out) {
    if (is.test != 1 || is.write != 0 || is.compare != kEqual) return false;
    *out = is;
    out->write = 1, out->compare = kLessOrEqual;
    return true;
}

int OnInitMesh(void* mesh, const void* init) {
    const void* before = t_mesh;
    t_mesh = mesh;  // it gets its name before its draws
    const int r = g_call.initMesh(mesh, init);
    t_mesh = before;
    return r;
}

int OnInitSet(void* set, const void* init, const void* settings) {
    if (!IsHologram(t_mesh)) return g_call.initSet(set, init, settings);
    t_set = set, t_changed = false;
    const int r = g_call.initSet(set, init, settings);
    t_set = nullptr;
    if (r != 0 || !t_changed) return r;
    const u16 flags = At<u16>(set, kSetFlags) & u16(~kDepthDraws);
    std::memcpy(static_cast<u8*>(set) + kSetFlags, &flags, sizeof flags);
    if (!g_told.exchange(true)) log::Log("fullview: the hologram's solid parts are drawn once, without a depth draw before");
    return r;
}

int OnInitDraw(void* draw, const void* init) {
    // The set's own draw is at its start; the depth draws lie elsewhere.
    if (t_set == nullptr || draw != t_set || !IsSolid(init)) return g_call.initDraw(draw, init);
    const u32 state = StateFor(At<u32>(init, kInitDepth));
    if (state == ~0u) return g_call.initDraw(draw, init);
    alignas(16) u8 copy[kInitSize];
    std::memcpy(copy, init, sizeof copy);
    std::memcpy(copy + kInitDepth, &state, sizeof state);
    t_changed = true;
    return g_call.initDraw(draw, copy);
}

void SetDrawOnceForTest(const DrawOnceCalls& calls) {
    g_call = calls;
    g_from = g_to = ~0u, g_full = false;
}

bool InstallDrawOnce(void* lib, u64 bias) {
    const auto find = [lib](const char* name) { return dlsym(lib, name); };
    DrawOnceCalls c;
    c.state = reinterpret_cast<decltype(c.state)>(find(kState));
    c.add = reinterpret_cast<decltype(c.add)>(find(kAdd));
    c.pool = reinterpret_cast<const void* const*>(bias + kPool);
    c.initMesh = reinterpret_cast<decltype(c.initMesh)>(find(kInitMesh));
    c.initSet = reinterpret_cast<decltype(c.initSet)>(find(kInitSet));
    c.initDraw = reinterpret_cast<decltype(c.initDraw)>(find(kInitDraw));
    if (c.state == nullptr || c.add == nullptr || c.initMesh == nullptr || c.initSet == nullptr || c.initDraw == nullptr) {
        log::Log("fullview: the hologram is drawn twice: a function is missing");
        return false;
    }
    g_call = c;
    // The first two change nothing without the third. A detour may run before HookImport returns: g_call is already whole.
    const struct {
        const char* name;
        void* ours;
        void** next;
    } hooks[] = {{kInitDraw, reinterpret_cast<void*>(&OnInitDraw), reinterpret_cast<void**>(&g_call.initDraw)},
                 {kInitMesh, reinterpret_cast<void*>(&OnInitMesh), reinterpret_cast<void**>(&g_call.initMesh)},
                 {kInitSet, reinterpret_cast<void*>(&OnInitSet), reinterpret_cast<void**>(&g_call.initSet)}};
    for (const auto& h : hooks) {
        void* before = nullptr;
        const hook::Result r = hook::HookImport("libr15.so", h.name, h.ours, &before);
        if (!r.ok) {
            log::Log("fullview: the hologram is drawn twice: %s", r.reason.c_str());
            return false;
        }
        *h.next = before;
    }
    log::Log("fullview: the hologram's second draw: off");
    return true;
}

}  // namespace evr::quest::fullview
