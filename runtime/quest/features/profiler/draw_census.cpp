#include "features/profiler/draw_census.h"

#include <dlfcn.h>

#include <atomic>
#include <cstring>
#include <ctime>

#include "crash/guard.h"
#include "hook/import_hook.h"
#include "log/log.h"

namespace evr::quest::profiler::census {
namespace {

using u64 = std::uint64_t;
using u32 = std::uint32_t;

// READ in libr15 (CGScene::PrivInitMeshes, RenderActorMeshes; CGMesh::Render; CGDrawDataSet::RenderCommon).
constexpr u64 kSceneResource = 0x20, kSceneMeshes = 0x30, kResourceName = 0x38, kMeshSize = 0x268;
constexpr u64 kMeshData = 0, kMeshSets = 8, kMeshSetCount = 0x38, kDataMiddle = 0x54;
constexpr u64 kSetSize = 0x778, kSetMore = 0x708, kSetMoreCount = 0x710, kDrawSize = 0x700;

constexpr const char* kActor = "_ZNK10NRadEngine7CGScene17RenderActorMeshesERKNS_14SRenderContextE";
constexpr const char* kLevel = "_ZNK10NRadEngine7CGScene17RenderLevelMeshesERKNS_14SRenderContextE";
constexpr const char* kMesh = "_ZNK10NRadEngine6CGMesh6RenderERNS_19SGMeshRenderContextEt";
constexpr const char* kCopies = "_ZNK10NRadEngine6CGMesh15RenderInstancedERNS_19SGMeshRenderContextEttRKNS_8C3VectorE";
constexpr const char* kDraw = "_ZNK10NRadEngine10CGDrawData6RenderERNS_15SGThreadContextEjj";

constexpr u32 kMost = 16384;
constexpr u64 kEvery = 2000000000ull;
Range g_ranges[kMost];  // written by any thread between two passes, read by the profiler's a while after
Draw g_draws[kMost];
std::atomic<u32> g_rangeCount{0}, g_drawCount{0};
std::atomic<int> g_state{0};  // 0 not installed, 1 writing down, 2 done, 3 waiting for its time
std::atomic<u64> g_doneAt{0};
void *g_actor = nullptr, *g_level = nullptr, *g_mesh = nullptr, *g_copies = nullptr, *g_draw = nullptr;
thread_local u64 t_scene = 0;
thread_local char t_kind = 'I';

u64 Now() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<u64>(t.tv_sec) * 1000000000ull + static_cast<u64>(t.tv_nsec);
}
bool On() { return g_state.load(std::memory_order_relaxed) == 1; }
u64 Word(u64 at) {
    u64 v = 0;
    return at != 0 && guard::TryRead(at, &v, 8) ? v : 0;
}
void Keep(const Range& r) {
    const u32 i = g_rangeCount.fetch_add(1, std::memory_order_relaxed);
    if (i < kMost) g_ranges[i] = r;
}

void NoteMesh(u64 mesh, bool copies) {
    const u64 data = Word(mesh + kMeshData), sets = Word(mesh + kMeshSets), n = Word(mesh + kMeshSetCount);
    if (sets == 0 || n == 0 || n > 256) return;
    Range r;
    r.mesh = mesh;
    guard::TryRead(data + kDataMiddle, r.at, sizeof r.at);
    if (copies || t_scene == 0) {
        r.kind = 'I', r.name = Word(data);
    } else {
        r.kind = t_kind, r.scene = t_scene, r.name = Word(Word(t_scene + kSceneResource) + kResourceName);
        r.index = static_cast<u32>((mesh - Word(t_scene + kSceneMeshes)) / kMeshSize);
    }
    r.from = sets, r.to = sets + n * kSetSize;
    Keep(r);
    for (u64 i = 0; i < n; ++i) {
        const u64 more = Word(sets + i * kSetSize + kSetMore), count = Word(sets + i * kSetSize + kSetMoreCount);
        if (more == 0 || count == 0 || count > 64) continue;
        r.from = more, r.to = more + count * kDrawSize;
        Keep(r);
    }
}

void DScene(void* original, char kind, void* scene, void* context) {
    const u64 before = t_scene;
    const char beforeKind = t_kind;
    t_scene = reinterpret_cast<u64>(scene), t_kind = kind;
    reinterpret_cast<void (*)(void*, void*)>(original)(scene, context);
    t_scene = before, t_kind = beforeKind;
}
void DActor(void* scene, void* context) { DScene(g_actor, 'A', scene, context); }
void DLevel(void* scene, void* context) { DScene(g_level, 'L', scene, context); }
void DMesh(void* mesh, void* context, u32 mask) {
    if (On()) NoteMesh(reinterpret_cast<u64>(mesh), false);
    reinterpret_cast<void (*)(void*, void*, u32)>(g_mesh)(mesh, context, mask);
}
void DCopies(void* mesh, void* context, u32 mask, u32 mask2, void* at) {
    if (On()) NoteMesh(reinterpret_cast<u64>(mesh), true);
    reinterpret_cast<void (*)(void*, void*, u32, u32, void*)>(g_copies)(mesh, context, mask, mask2, at);
}
void DDraw(void* data, void* context, u32 a, u32 b) {
    const auto draw = reinterpret_cast<void (*)(void*, void*, u32, u32)>(g_draw);
    if (!On()) return draw(data, context, a, b);
    const u64 from = Now();
    draw(data, context, a, b);
    const u64 took = Now() - from;
    const u32 i = g_drawCount.fetch_add(1, std::memory_order_relaxed);
    if (i < kMost) g_draws[i] = {reinterpret_cast<u64>(data), static_cast<u32>(std::min<u64>(took, 0xffffffffu))};
}

}  // namespace

void Install(void* libr15) {
    struct Call {
        const char* symbol;
        void* ours;
        void** theirs;
    };
    const Call calls[] = {{kActor, reinterpret_cast<void*>(&DActor), &g_actor}, {kLevel, reinterpret_cast<void*>(&DLevel), &g_level},
                          {kMesh, reinterpret_cast<void*>(&DMesh), &g_mesh}, {kCopies, reinterpret_cast<void*>(&DCopies), &g_copies},
                          {kDraw, reinterpret_cast<void*>(&DDraw), &g_draw}};
    for (const Call& c : calls)  // before any slot changes: the game may call at once
        if ((*c.theirs = dlsym(libr15, c.symbol)) == nullptr) return log::Log("profiler: draws not counted: %s not found", c.symbol);
    for (const Call& c : calls) {  // on top of features/fullview, which hooks most of them
        void* before = nullptr;
        const hook::Result r = hook::ChainImport("libr15.so", c.symbol, c.ours, &before);
        if (!r.ok) return log::Log("profiler: draws not counted: %s: %s", c.symbol, r.reason.c_str());  // those that went in pass the calls on
        *c.theirs = before;
    }
    log::Log("profiler: one frame's draws every 2 s, by model");
    g_doneAt.store(Now());
    g_state.store(3);
}

void OnPass(std::uint64_t now) {
    const int s = g_state.load(std::memory_order_acquire);
    if (s == 1) return g_doneAt.store(now), g_state.store(2, std::memory_order_release);
    if (s != 3 || now - g_doneAt.load(std::memory_order_relaxed) < kEvery) return;
    g_rangeCount.store(0), g_drawCount.store(0);
    g_state.store(1, std::memory_order_release);
}

std::string Take(double at) {
    if (g_state.load(std::memory_order_acquire) != 2 || Now() - g_doneAt.load() < 100000000ull) return {};  // a thread may still be in its last call
    const u32 r = g_rangeCount.load(), d = g_drawCount.load();
    const std::string out = Report(at, {g_ranges, g_ranges + std::min(r, kMost)}, {g_draws, g_draws + std::min(d, kMost)},
                                   (r > kMost ? r - kMost : 0) + (d > kMost ? d - kMost : 0));
    g_state.store(3, std::memory_order_release);
    return out;
}

}  // namespace evr::quest::profiler::census
