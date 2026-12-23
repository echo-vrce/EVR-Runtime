#include "features/fullview/draw_once.h"

#include <dlfcn.h>

#include <atomic>
#include <cstring>
#include <iterator>
#include <mutex>

#include "hook/import_hook.h"
#include "log/log.h"

namespace evr::quest::fullview {
namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr u64 kModels[] = {
    0x2a164eab3ceec39f,  // the hologram of the map, on the table in combat's lobbies and in Gauss
    0x202e31502c508f31,  // the one in Dyson
    0xc00f28d90b8f1ebd,  // the one in Combustion
    0x7c89003d12df93d7,  // the one in Fission
    0x7f0e0bee8f7fbb1d,  // the Christmas lobby's string of lights
};
constexpr const char* kInitMesh = "_ZN10NRadEngine6CGMesh10InitializeERKNS_10SGMeshInitE";
constexpr const char* kInitSet = "_ZN10NRadEngine13CGDrawDataSet10InitializeERKNS_14SGDrawDataInitERKNS0_18SGDrawDataSettingsE";
constexpr const char* kInitDraw = "_ZN10NRadEngine10CGDrawData10InitializeERKNS_14SGDrawDataInitE";
constexpr const char* kState = "_ZN10NRadEngine14CGRawInterface24GetDepthStencilStateDescEj";
constexpr const char* kAdd = "_ZN10NRadEngine14CGRawInterface20AddDepthStencilStateERKNS_23SGDepthStencilStateDescE";
constexpr u64 kPool = 0x379b2b8, kPoolFree = 0x30, kPoolSize = 0x84;

constexpr u64 kInitSize = 0x3d8, kInitDepth = 0x3cc;                     // SGDrawDataInit; its SGRenderStateDesc is at 0x3c8
constexpr u64 kShaders = 0x388, kMaterial = 0x8, kData = 0x70, kType = 0x1a;  // of it, to the type of the material
constexpr u16 kLastSolid = 1;                                            // 0 and 1; 10 leaves its holes to the depth draw
constexpr u64 kNoDepth = 0x29, kSecondDepth = 0x2f, kOutline = 0x68;      // SGDrawDataSettings
constexpr u64 kOwnShaders = 0x8;                                         // four of them, for its depth draws
constexpr u64 kSetFlags = 0x72c;                                         // CGDrawDataSet
constexpr u16 kDepthDraws = 0x30;                                        // RenderCommon collects the depth draws by these alone
constexpr u32 kEqual = 2, kLessOrEqual = 3;                  // VkCompareOp

DrawOnceCalls g_call;
std::mutex g_mutex;
struct Pair {
    u32 from, to;  // a depth state of the game's and ours for it
};
Pair g_pairs[4];  // under g_mutex. The game's pool is small: never one state more than there are kinds of them
u32 g_pairCount = 0;
std::atomic<bool> g_full{false};
bool g_all = false;
std::atomic<u32> g_once{0}, g_kept[4];  // draws made, by Why
enum Why : int { kOwnShader, kOutlined, kInstanced, kOther, kNone = -1 };
thread_local const void* t_mesh = nullptr;
thread_local const void* t_set = nullptr;  // of one of kModels, being made
thread_local bool t_changed = false;

template <class T>
T At(const void* base, u64 offset) {
    T v{};
    std::memcpy(&v, static_cast<const u8*>(base) + offset, sizeof v);
    return v;
}

bool IsOurs(const void* mesh) {
    const void* header = mesh == nullptr ? nullptr : At<const void*>(mesh, 0);
    if (header == nullptr) return false;
    const u64 name = At<u64>(header, 0);
    for (u64 m : kModels)
        if (m == name) return true;
    return false;
}

/// Why a set of any other model needs its depth draw: that draw does more than write the depth the main one writes.
Why Needs(const void* settings) {
    for (u64 i = 0; i < 4; ++i)
        if (At<const void*>(settings, kOwnShaders + 8 * i) != nullptr) return kOwnShader;  // it may cut holes
    if (At<u32>(settings, kOutline) != 0) return kOutlined;     // it marks the outline's stencil
    return At<u8>(settings, kSecondDepth) != 0 ? kInstanced : kNone;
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
    for (u32 i = 0; i < g_pairCount; ++i)
        if (g_pairs[i].from == is) return std::memcmp(g_call.state(g_pairs[i].to), &want, sizeof want) == 0 ? g_pairs[i].to : ~0u;
    if (g_pairCount == std::size(g_pairs) || At<u64>(pool, kPoolFree) == 0) {  // AddDepthStencilState ends the game without room
        if (!g_full.exchange(true)) log::Log("fullview: a model is drawn twice: no room for a depth state");
        return ~0u;
    }
    const u32 to = g_call.add(want);
    g_pairs[g_pairCount++] = {is, to};
    return to;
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
    const bool ours = IsOurs(t_mesh);
    if (t_mesh == nullptr || (!ours && !g_all)) return g_call.initSet(set, init, settings);
    if (!ours && (!IsSolid(init) || At<u8>(settings, kNoDepth) != 0)) return g_call.initSet(set, init, settings);
    if (const Why why = ours ? kNone : Needs(settings); why != kNone) {
        g_kept[why].fetch_add(1, std::memory_order_relaxed);
        return g_call.initSet(set, init, settings);
    }
    t_set = set, t_changed = false;
    const int r = g_call.initSet(set, init, settings);
    t_set = nullptr;
    if (r != 0 || !t_changed) {
        g_kept[kOther].fetch_add(1, std::memory_order_relaxed);
        return r;
    }
    const u16 flags = At<u16>(set, kSetFlags) & u16(~kDepthDraws);
    std::memcpy(static_cast<u8*>(set) + kSetFlags, &flags, sizeof flags);
    g_once.fetch_add(1, std::memory_order_relaxed);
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

void LogDrawOnce() {
    static u32 told = 0;  // the game loop's thread only
    const u32 once = g_once.load(std::memory_order_relaxed);
    if (once == told) return;
    told = once;
    log::Log("fullview: solid draws made so far: %u drawn once; twice as before: %u with a depth shader of their own, %u with an outline, "
             "%u instanced, %u other", once, g_kept[kOwnShader].load(), g_kept[kOutlined].load(), g_kept[kInstanced].load(), g_kept[kOther].load());
}

void SetDrawOnceForTest(const DrawOnceCalls& calls, bool all) {
    g_call = calls, g_all = all;
    g_pairCount = 0, g_full = false;
}

bool InstallDrawOnce(void* lib, u64 bias, bool all) {
    const auto find = [lib](const char* name) { return dlsym(lib, name); };
    DrawOnceCalls c;
    c.state = reinterpret_cast<decltype(c.state)>(find(kState));
    c.add = reinterpret_cast<decltype(c.add)>(find(kAdd));
    c.pool = reinterpret_cast<const void* const*>(bias + kPool);
    c.initMesh = reinterpret_cast<decltype(c.initMesh)>(find(kInitMesh));
    c.initSet = reinterpret_cast<decltype(c.initSet)>(find(kInitSet));
    c.initDraw = reinterpret_cast<decltype(c.initDraw)>(find(kInitDraw));
    if (c.state == nullptr || c.add == nullptr || c.initMesh == nullptr || c.initSet == nullptr || c.initDraw == nullptr) {
        log::Log("fullview: the heavy models are drawn twice: a function is missing");
        return false;
    }
    g_call = c, g_all = all;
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
            log::Log("fullview: the heavy models are drawn twice: %s", r.reason.c_str());
            return false;
        }
        *h.next = before;
    }
    if (all) log::Log("fullview: the second draw of every solid model: off");
    else log::Log("fullview: the second draw of %u heavy models: off (evr-off-drawonce keeps the others')", unsigned(std::size(kModels)));
    return true;
}

}  // namespace evr::quest::fullview
