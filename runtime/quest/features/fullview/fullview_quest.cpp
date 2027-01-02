#include "features/fullview/fullview_quest.h"

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "features/arena/in_arena.h"
#include "features/fullview/blocks.h"
#include "features/fullview/movers.h"
#include "features/fullview/sight.h"
#include "features/fullview/view_math.h"
#include "game/switches.h"
#include "crash/guard.h"
#include "hook/hook.h"
#include "hook/import_hook.h"
#include "log/log.h"

namespace evr::quest::fullview {
namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

struct Pin {
    const char* name;
    u64 at;
    u32 first;
};
constexpr Pin kCameras = {"_ZN10NRadEngine7CCanvas13UpdateCamerasEPPNS_11CCameraNodeE", 0x25eb360, 0x6db63bef};
constexpr Pin kOcclusion = {"_ZN10NRadEngine16COcclusionCullCS6UpdateEv", 0x1640530, 0xd10483ff};
constexpr Pin kPrepare = {"_ZN10NRadEngine14CFrustumCuller7PrepareERKNS_9C44MatrixEj", 0x1825724, 0};
constexpr Pin kProjection = {"_ZN10NRadEngine3CVR10ProjectionENS_7EEyeIdxEff", 0x1a73684, 0xd10283ff};
constexpr Pin kViewports = {"_ZN10NRadEngine14CGRenderConfig18NumActiveViewportsEv", 0x1828e74, 0};
constexpr Pin kVr = {"_ZN10NRadEngine14CGRenderConfig9VREnabledEv", 0x182dcfc, 0};
constexpr Pin kSphere = {"_ZNK10NRadEngine14CFrustumCullCS14BoundingSphereENS_18SCompactPoolHandleE", 0x157e060, 0xf9406408};
constexpr Pin kBox = {"_ZNK10NRadEngine14CFrustumCullCS9LevelAABBENS_18SCompactPoolHandleE", 0x157e084, 0xf9406409};
constexpr Pin kOcclusionOn = {"_ZN10NRadEngine14CGRenderConfig23OcclusionCullingEnabledEv", 0x188d6f0, 0};

constexpr u64 kFov = 0x37a33ac;      // CVR: the headset's suggested field of view, two floats in degrees
constexpr u64 kContexts = 0x13a30;   // CCanvas: its culling contexts (CCanvas::CullingContext)
constexpr u64 kContextSize = 0x1f0, kCuller = 0x10, kViewProj = 0x180;
constexpr u64 kCount = 0xf4, kMasks = 0x150, kSpaceMask = 0x218;  // COcclusionCullCS
constexpr u64 kEntries = 0xf8, kFrustum = 0x140;  // its entries (16 bytes: u16 place in the level's list, u16 flags, u32 handle at 8)
constexpr u16 kIsBox = 2;  // of the flags: a static box, not a sphere (InitOcclusionCullCI 0x163ea34)

constexpr Pin kActorMeshes = {"_ZNK10NRadEngine7CGScene17RenderActorMeshesERKNS_14SRenderContextE", 0x18c1b3c, 0xd10103ff};
constexpr const char* kMeshRender = "_ZNK10NRadEngine6CGMesh6RenderERNS_19SGMeshRenderContextEt";
constexpr u64 kSceneResource = 0x20, kSceneMeshes = 0x30, kSceneMeshCount = 0x60, kScenePlace = 0x348 + 0x30;  // the last row of its matrix
constexpr u64 kResourceName = 0x38, kMeshSize = 0x268;
constexpr const char* kMeshCopies = "_ZNK10NRadEngine6CGMesh15RenderInstancedERNS_19SGMeshRenderContextEttRKNS_8C3VectorE";
constexpr const char* kDraw = "_ZNK10NRadEngine10CGDrawData6RenderERNS_15SGThreadContextEjj";
// CGMesh::Render draws nothing: it hands each CGDrawDataSet to the frame's collector, and CGDrawData::Render runs later.
constexpr const char* kCollect = "_ZNK10NRadEngine13CGDrawDataSet12RenderCommonERNS_17CGRenderCollectorEttijj";
// CGDrawDataSet: its main CGDrawData at 0; more of them (depth, outline, shadows) at kExtras, of which kPrepass is one's number.
constexpr u64 kExtras = 0x708, kExtraCount = 0x710, kPrepass = 0x721, kSetFlags = 0x72c, kDrawDataSize = 0x700;
constexpr u8 kHasPrepass = 0x10;
// CGDrawData::RenderPS (0x1837198) ends in vkCmdDrawIndexed with these, through the engine's table of Vulkan functions.
constexpr u64 kIndexedFlag = 0x301, kIndices = 0x544, kFirstIndex = 0x548, kVkTable = 0x370f360, kVkDevice = 0xb50, kVkDrawIndexed = 0x3b0;

u64 g_bias = 0;
void* volatile g_cameras = nullptr;
void* volatile g_occlusion = nullptr;
void (*g_prepare)(void*, const Matrix*, u32) = nullptr;
Matrix (*g_projection)(int, float, float) = nullptr;
u32 (*g_viewports)() = nullptr;
u32 (*g_vr)() = nullptr;
u32 (*g_occlusionOn)() = nullptr;
float g_fx = 1, g_fy = 1;  // the game's main thread only
u32 g_frame = 0;

struct Sphere {
    float v[4];
};
struct Box {
    float v[6];
};
Sphere (*g_sphere)(void*, u64) = nullptr;
Box (*g_box)(void*, u64) = nullptr;
std::string (*g_source)() = nullptr;
// The engine updates every loaded level's system at once, each on a thread of its own.
std::mutex g_mutex;  // all below, to g_count
Sight g_sight;
std::atomic<std::string (*)()> g_combatSource{nullptr};
std::atomic<u32> g_addedFirst{0}, g_addedCount{0};  // the runtime's own pieces in combat's part
Sight g_combatSight;  // the pieces of combat's part, a level of its own with a system of its own
struct {
    u32 frames = 0, matched = 0, hidden = 0;
} g_combatCount;
std::vector<Point> g_eyes;  // where this frame's views look from
bool g_used = false;        // g_eyes were read: the next view starts them anew
bool g_blind = false;       // a view has no such point
struct {
    u32 frames = 0, known = 0, hidden = 0, matched = 0, blind = 0;
    Probe best;
} g_count;
std::atomic<float> g_view[3];  // for the profiler
std::atomic<int> g_hiddenNow{-1};

u64 Now() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return u64(t.tv_sec) * 1000000000ull + u64(t.tv_nsec);
}

// Models drawn whole or not at all (movers.h). The game thread writes the looks, the threads that draw read them.
// Two lobbies have tables: the Christmas one, known by the wall table (g_levelAt), and the ordinary one with combat's part,
// known by the hologram standing in its place while the lobby is not the Christmas one.
enum Lobby { kNoLobby = -1, kChristmas, kPlain, kLobbies };
std::string (*g_moversSource[kLobbies])() = {};
void *g_actorMeshes = nullptr, *g_meshRender = nullptr;
std::atomic<const Movers*> g_movers[kLobbies];  // made once, never freed
std::mutex g_looksMutex;
std::vector<Look> g_looks;                  // of the last kFresh, all of them made with g_looksLobby's tables
int g_looksLobby = kNoLobby;                // under g_looksMutex
std::atomic<u64> g_levelAt{0};              // when the wall table last fitted the level
constexpr u64 kFresh = 60000000;            // ns: this frame's views and the last ones', whichever is being drawn
constexpr u64 kLevelFresh = 500000000;
std::atomic<u64> g_plainAt{0};              // when the hologram was last about to be drawn in the ordinary lobby
bool (*g_isChristmas)() = nullptr;
std::atomic<u32> g_partsAsked{0}, g_partsHidden{0};

// Lobby-wide models, block by block (blocks.h). The game thread says what the last views saw, the threads that draw ask.
using DrawIndexed = void (*)(void* commands, u32 indices, u32 copies, u32 first, std::int32_t vertex, u32 copy);
std::string (*g_blocksSource[kLobbies])() = {};
std::atomic<const Blocks*> g_blocks[kLobbies];  // made once, never freed
void *g_meshCopies = nullptr, *g_draw = nullptr, *g_collect = nullptr;
std::atomic<DrawIndexed> g_drawIndexed{nullptr};
std::vector<std::uint8_t> g_blocksSeen;  // under g_looksMutex; by any look of the last kFresh
std::atomic<u64> g_looksAt{0};
std::atomic<u64> g_trisAsked{0}, g_trisLeft{0};
thread_local u64 t_mesh = 0;  // the mesh being collected, if the table has it
struct Collected {
    u64 mesh = 0, at = 0;
};
std::mutex g_collectedMutex;
std::unordered_map<u64, Collected> g_collected;  // CGDrawData -> its mesh, for the draw later in the frame
struct Plan {
    u32 first = 0, count = 0;
    std::size_t n = 0;  // 0: draw as it is
    Run runs[kMostRuns];
};
thread_local Plan t_plan;

thread_local const std::vector<u64>* t_hidden = nullptr;  // the meshes to leave out of the model being drawn

bool MayBePlain() { return g_isChristmas != nullptr && !g_isChristmas(); }

/// Whose tables count now.
int LobbyNow(u64 now) {
    if (now - g_levelAt.load(std::memory_order_relaxed) <= kLevelFresh) return kChristmas;
    return MayBePlain() && now - g_plainAt.load(std::memory_order_relaxed) <= kLevelFresh ? kPlain : kNoLobby;
}

void DropOld(std::vector<Look>* looks, u64 now) {
    looks->erase(std::remove_if(looks->begin(), looks->end(), [now](const Look& l) { return now > l.at && now - l.at > kFresh; }), looks->end());
}

void JoinBlocks() {  // under g_looksMutex
    g_blocksSeen.clear();
    for (const Look& l : g_looks) {
        g_blocksSeen.resize(std::max(g_blocksSeen.size(), l.blocks.size()));
        for (std::size_t i = 0; i < l.blocks.size(); ++i) g_blocksSeen[i] |= l.blocks[i];
    }
}

void NoteLook(const Matrix& culling, const Point& eye, bool known) {
    const int lobby = LobbyNow(Now());
    if (lobby == kNoLobby) return;
    const Movers* movers = g_movers[lobby].load(std::memory_order_acquire);
    const Blocks* blocks = g_blocks[lobby].load(std::memory_order_acquire);
    if (movers == nullptr && blocks == nullptr) return;
    Look l;
    l.at = Now(), l.view = culling;
    if (known && movers != nullptr) movers->From(eye, &l);
    if (blocks != nullptr) blocks->See(culling, eye, known, &l.blocks);
    std::lock_guard<std::mutex> hold(g_looksMutex);
    if (g_looksLobby != lobby) g_looks.clear(), g_looksLobby = lobby;
    DropOld(&g_looks, l.at);
    if (g_looks.size() >= 32) g_looks.erase(g_looks.begin());  // the oldest one
    g_looksAt.store(l.at, std::memory_order_relaxed);
    g_looks.push_back(std::move(l));
    JoinBlocks();
}

constexpr const char* kLobbyName[kLobbies] = {"Christmas", "ordinary"};

/// The tables for use with combat are made together, by drawing: where combat's own is, the others are of that kind too.
float NearOfTables(int lobby) {
    static const bool drawn = [] {
        const auto source = g_combatSource.load();
        return source != nullptr && !source().empty();
    }();
    return lobby == kChristmas && drawn ? Sight::kNearDrawn : Sight::kNear;
}

void LoadMovers(int lobby) {
    static u32 asks[kLobbies] = {};  // the packs may be in use later than the first frame
    u32& asked = asks[lobby];
    if (g_moversSource[lobby] == nullptr || g_meshRender == nullptr || g_movers[lobby].load() != nullptr || asked >= 40 * 90 || asked++ % 90 != 0) return;
    std::string bytes = g_moversSource[lobby]();
    if (bytes.empty()) return;
    auto made = std::make_unique<Movers>();
    const bool ok = made->Read(std::move(bytes));
    log::Log("fullview: parts of the %s lobby's lights and hologram that cannot be seen: %s", kLobbyName[lobby], ok ? "known, and not drawn" : "the table is damaged");
    made->SetNear(NearOfTables(lobby));
    if (ok) g_movers[lobby].store(made.release(), std::memory_order_release);
    else g_moversSource[lobby] = nullptr;
}

void DDrawIndexed(void* commands, u32 indices, u32 copies, u32 first, std::int32_t vertex, u32 copy) {
    const DrawIndexed draw = g_drawIndexed.load(std::memory_order_relaxed);
    const Plan& p = t_plan;
    if (p.n == 0 || p.first != first || p.count != indices) return draw(commands, indices, copies, first, vertex, copy);
    for (std::size_t i = 0; i < p.n; ++i) draw(commands, p.runs[i].count, copies, p.runs[i].first, vertex, copy);
}

/// The engine fills its table when it makes the device, long after Install.
void HookDrawIndexed() {
    static u32 asked = 0;
    if ((g_blocks[kChristmas].load() == nullptr && g_blocks[kPlain].load() == nullptr) || g_drawIndexed.load() != nullptr || asked++ != 0) return;
    void *table = nullptr, *device = nullptr, *have = nullptr;
    void* vk = dlopen("libvulkan.so", RTLD_NOW);
    const auto get = reinterpret_cast<void* (*)(void*, const char*)>(vk == nullptr ? nullptr : dlsym(vk, "vkGetDeviceProcAddr"));
    if (get == nullptr || !guard::TryRead(g_bias + kVkTable, &table, 8) || table == nullptr ||
        !guard::TryRead(reinterpret_cast<u64>(table) + kVkDevice, &device, 8) || device == nullptr ||
        !guard::TryRead(reinterpret_cast<u64>(table) + kVkDrawIndexed, &have, 8) || have == nullptr || have != get(device, "vkCmdDrawIndexed"))
        return log::Log("fullview: large models are drawn whole: the Vulkan functions are not where they should be");
    g_drawIndexed.store(reinterpret_cast<DrawIndexed>(have));
    void* ours = reinterpret_cast<void*>(&DDrawIndexed);
    std::memcpy(static_cast<u8*>(table) + kVkDrawIndexed, &ours, 8);
    log::Log("fullview: large models: only the blocks in sight are drawn");
}

void LoadBlocks(int lobby) {
    static u32 asks[kLobbies] = {};
    u32& asked = asks[lobby];
    if (g_blocksSource[lobby] == nullptr || g_draw == nullptr || g_blocks[lobby].load() != nullptr || asked >= 40 * 90 || asked++ % 90 != 0) return;
    std::string bytes = g_blocksSource[lobby]();
    if (bytes.empty()) return;
    auto made = std::make_unique<Blocks>();
    const bool ok = made->Read(std::move(bytes));
    log::Log("fullview: large models of the %s lobby: %zu draws in %zu blocks%s", kLobbyName[lobby], made->Draws(), made->Count(), ok ? "" : ": the table is damaged");
    made->SetNear(NearOfTables(lobby));
    if (ok) g_blocks[lobby].store(made.release(), std::memory_order_release);
    else g_blocksSource[lobby] = nullptr;
}

u64 KnownMesh(void* mesh) {
    const int lobby = LobbyNow(Now());
    const Blocks* blocks = lobby == kNoLobby ? nullptr : g_blocks[lobby].load(std::memory_order_acquire);
    if (blocks == nullptr || g_drawIndexed.load(std::memory_order_relaxed) == nullptr) return 0;
    u64 data = 0, name = 0;
    std::memcpy(&data, mesh, 8);
    if (data == 0) return 0;
    std::memcpy(&name, reinterpret_cast<const void*>(data), 8);
    return blocks->Has(name) ? name : 0;
}

void DMeshCopies(void* mesh, void* context, u32 mask, u32 mask2, void* at) {
    if (arena::Here()) return reinterpret_cast<void (*)(void*, void*, u32, u32, void*)>(g_meshCopies)(mesh, context, mask, mask2, at);
    const u64 before = t_mesh;
    t_mesh = KnownMesh(mesh);
    reinterpret_cast<void (*)(void*, void*, u32, u32, void*)>(g_meshCopies)(mesh, context, mask, mask2, at);
    t_mesh = before;
}

void DDraw(void* data, void* context, u32 a, u32 b) {
    const auto draw = reinterpret_cast<void (*)(void*, void*, u32, u32)>(g_draw);
    if (arena::Here()) return draw(data, context, a, b);
    const u64 mesh = MeshOf(data);
    if (mesh == 0) return draw(data, context, a, b);
    bool hidden = false;
    t_plan.n = PlanDraw(mesh, data, &t_plan.first, &t_plan.count, t_plan.runs, &hidden);
    if (!hidden) draw(data, context, a, b);
    t_plan.n = 0;
}

void DCollect(void* set, void* collector, u32 mask, u32 mask2, int sort, u32 a, u32 b) {
    if (t_mesh != 0 && !arena::Here() && !Collect(t_mesh, set)) return;
    reinterpret_cast<void (*)(void*, void*, u32, u32, int, u32, u32)>(g_collect)(set, collector, mask, mask2, sort, a, b);
}

void DMeshRender(void* mesh, void* context, u32 mask) {
    if (arena::Here()) return reinterpret_cast<void (*)(void*, void*, u32)>(g_meshRender)(mesh, context, mask);
    if (t_hidden != nullptr)
        for (u64 m : *t_hidden)
            if (m == reinterpret_cast<u64>(mesh)) return;
    const u64 before = t_mesh;
    t_mesh = KnownMesh(mesh);
    reinterpret_cast<void (*)(void*, void*, u32)>(g_meshRender)(mesh, context, mask);
    t_mesh = before;
}

void DActorMeshes(void* scene, void* context) {
    if (arena::Here()) return reinterpret_cast<void (*)(void*, void*)>(g_actorMeshes)(scene, context);
    static thread_local std::vector<u64> hidden;
    const Unseen u = UnseenMeshes(scene, &hidden);
    if (u == Unseen::kAll) return;
    const auto* before = t_hidden;
    t_hidden = u == Unseen::kSome ? &hidden : nullptr;
    reinterpret_cast<void (*)(void*, void*)>(g_actorMeshes)(scene, context);
    t_hidden = before;
}

/// CFrustumCullCS::LevelAABB checks nothing: a piece whose box is missing would have it read far outside its table.
bool HasBox(const void* frustum, u32 handle) {
    const u8* self = static_cast<const u8*>(frustum);
    const u8 *index = nullptr, *entries = nullptr, *boxes = nullptr;
    std::memcpy(&index, self + 0xc8, 8);
    std::memcpy(&entries, self + 0xf8, 8);
    std::memcpy(&boxes, self + 0x138, 8);
    if (index == nullptr || entries == nullptr || boxes == nullptr) return false;
    u16 at = 0, box = 0, flags = 0;
    std::memcpy(&at, index + (handle & 0xffff) * 4, 2);
    if (at == 0xffff) return false;
    std::memcpy(&box, entries + at * 8, 2);
    std::memcpy(&flags, entries + at * 8 + 6, 2);
    return box != 0xffff && (flags & kIsBox) != 0;
}

void NoteEye(const Matrix& vp) {
    std::lock_guard<std::mutex> hold(g_mutex);
    if (g_used) g_eyes.clear(), g_blind = false;
    g_used = false;
    Point p;
    if (EyeOf(vp, &p) && g_eyes.size() < 8) g_eyes.push_back(p);
    else g_blind = true;
}

void LogParts() {  // every 900 frames
    const u32 asked = g_partsAsked.exchange(0), left = g_partsHidden.exchange(0);
    if (asked != 0) log::Log("fullview: %u of %u parts of lights and hologram a frame were out of sight and not drawn", left / 900, asked / 900);
    const u64 tris = g_trisAsked.exchange(0) / 3 / 900, less = g_trisLeft.exchange(0) / 3 / 900;
    if (tris != 0) log::Log("fullview: %llu of %llu triangles of large models a frame were out of sight and not drawn",
                            static_cast<unsigned long long>(less), static_cast<unsigned long long>(tris));
}

/// Echo's own test for what stands behind walls does nothing on Quest. This is one for the pieces the table knows.
void PlaceOf(void* frustum, u32 handle, bool box, float* out) {
    if (!box) {
        const Sphere s = g_sphere(frustum, handle);
        return void(std::memcpy(out, s.v, sizeof s.v));
    }
    if (!HasBox(frustum, handle)) return void(std::memset(out, 0, 16));  // matches no piece: it stays
    const Box b = g_box(frustum, handle);
    float half = 0;
    for (int k = 0; k < 3; ++k) {
        const float h = (b.v[k + 3] - b.v[k]) / 2;
        out[k] = b.v[k] + h, half += h * h;
    }
    out[3] = std::sqrt(half);
}

/// The same for combat's part: only beside the Christmas lobby, whose walls the table was made with. g_mutex is held.
bool HideCombat(void* system) {
    const auto source = g_combatSource.load();
    if (source == nullptr) return false;
    if (g_combatSight.Pieces() == 0) {
        std::string bytes = source();
        if (bytes.empty()) return g_combatSource.store(nullptr), false;  // the packs are in use by now: the wall table came from them
        const bool ok = g_combatSight.Read(std::move(bytes));
        log::Log("fullview: what cannot be seen of combat's part: %s", ok ? "known, and not drawn" : "the table is damaged");
        if (!ok) g_combatSource.store(nullptr);
        g_combatSight.SetNear(Sight::kNearDrawn);
        return false;
    }
    u16 listed = 0;
    std::memcpy(&listed, static_cast<u8*>(system) + kCount, 2);
    if (listed * 2u < g_combatSight.Pieces() || g_blind || g_eyes.empty()) return false;
    if (Now() - g_levelAt.load(std::memory_order_relaxed) > kLevelFresh) return false;
    static std::vector<std::uint8_t> seen;
    seen.clear();
    for (const Point& p : g_eyes)
        if (!g_combatSight.AddSeen(p, &seen)) return false;
    u32 matched = 0;
    const u32 hidden = HidePieces(system, g_combatSight, seen, &PlaceOf, &matched, nullptr, {g_addedFirst.load(), g_addedCount.load()});
    if (matched == 0) return false;
    g_combatCount.matched += matched, g_combatCount.hidden += hidden;
    if (++g_combatCount.frames == 900) {
        log::Log("fullview: %u of %u pieces of combat's part cannot be seen and were not drawn (average)", g_combatCount.hidden / 900,
                 g_combatCount.matched / 900);
        g_combatCount = {};
    }
    return true;
}

/// True: this is the table's level and its masks are written.
bool HideUnseen(void* system) {
    std::lock_guard<std::mutex> hold(g_mutex);
    g_used = true;
    if (g_sphere == nullptr) return false;
    if (g_sight.Pieces() == 0) {
        static u32 asked = 0;  // the packs may be in use later than the first frame
        if (asked >= 40 * 90 || asked++ % 90 != 0) return false;
        std::string bytes = g_source();
        if (bytes.empty()) return false;
        const bool ok = g_sight.Read(std::move(bytes));
        g_sight.SetNear(NearOfTables(kChristmas));
        log::Log("fullview: what stands behind the Christmas lobby's walls: %s", ok ? "known, and not drawn" : "the table is damaged");
        if (!ok) g_sphere = nullptr;
        return false;
    }
    u16 listed = 0;
    std::memcpy(&listed, static_cast<u8*>(system) + kCount, 2);
    if (HideCombat(system)) return true;
    if (listed * 2u < g_sight.Pieces()) return false;  // another level's
    static std::vector<std::uint8_t> seen;
    seen.clear();
    bool known = !g_blind && !g_eyes.empty();
    for (const Point& p : g_eyes) known = known && g_sight.AddSeen(p, &seen);
    ++g_count.frames;
    g_count.blind += g_blind || g_eyes.empty();
    bool wrote = false;
    if (known) {
        ++g_count.known;
        const u32 matched = g_count.matched;
        const u32 hidden = HidePieces(system, g_sight, seen, &PlaceOf, &g_count.matched, &g_count.best);
        g_count.hidden += hidden;
        wrote = g_count.matched != matched;
        if (wrote) {
            g_levelAt.store(Now(), std::memory_order_relaxed);
            for (int i = 0; i < 3; ++i) g_view[i].store((&g_eyes[0].x)[i], std::memory_order_relaxed);
            g_hiddenNow.store(int(hidden), std::memory_order_relaxed);
        }
    }
    if (g_count.frames == 900) {
        LogParts();
        if (g_count.matched != 0)
            log::Log("fullview: %u of %u pieces behind walls were not drawn (average; the place was known in %u of %u frames)",
                     g_count.hidden / g_count.known, g_count.matched / g_count.known, g_count.known, g_count.frames);
        else {
            const Probe& b = g_count.best;
            const Point e = g_eyes.empty() ? Point{} : g_eyes[0];
            log::Log("fullview: the wall table is not used: %u updates, %u without an eye, %u in a known place; eye %.1f %.1f %.1f (%zu views); best "
                     "list: %u pieces, %u with a number of the table's, %u of them boxes, %u in place; first wrong: %u at %.1f %.1f %.1f, radius %.1f",
                     g_count.frames, g_count.blind, g_count.known, static_cast<double>(e.x), static_cast<double>(e.y), static_cast<double>(e.z),
                     g_eyes.size(), b.listed, b.inTable, b.boxes, b.found, b.piece, static_cast<double>(b.sphere[0]), static_cast<double>(b.sphere[1]),
                     static_cast<double>(b.sphere[2]), static_cast<double>(b.sphere[3]));
        }
        g_count = {};
    }
    return wrote;
}

void Measure() {
    float fov[2];
    std::memcpy(fov, reinterpret_cast<void*>(g_bias + kFov), sizeof fov);
    const Reach have{std::tan(fov[0] * 0.00872665f), std::tan(fov[1] * 0.00872665f)};
    const Reach l = ReachOf(g_projection(0, 0.1f, 1000)), r = ReachOf(g_projection(1, 0.1f, 1000));
    const Reach need{std::max(l.x, r.x), std::max(l.y, r.y)};
    const float fx = Factor(have.x, need.x), fy = Factor(have.y, need.y);
    if (std::fabs(fx - g_fx) > 0.01f || std::fabs(fy - g_fy) > 0.01f)
        log::Log("fullview: Echo drew what lies within %.1f degrees to the side and %.1f up or down; the eyes see %.1f and %.1f",
                 Degrees(have.x), Degrees(have.y), Degrees(need.x), Degrees(need.y));
    g_fx = fx;
    g_fy = fy;
}

void DCameras(u8* canvas, void* nodes) {
    reinterpret_cast<void (*)(u8*, void*)>(g_cameras)(canvas, nodes);
    if (arena::Here() || g_vr() == 0) return;
    if (g_frame++ % 90 == 0) Measure();
    for (int lobby = 0; lobby < kLobbies; ++lobby) LoadMovers(lobby), LoadBlocks(lobby);
    if (g_frame % 900 == 0 && LobbyNow(Now()) == kPlain) LogParts();
    HookDrawIndexed();
    u8* context = nullptr;
    std::memcpy(&context, canvas + kContexts, 8);
    if (context == nullptr) return;
    for (u32 n = g_viewports(); n != 0; --n, context += kContextSize) {
        Matrix vp;
        std::memcpy(&vp, context + kViewProj, sizeof vp);
        NoteEye(vp);
        Point eye;
        const bool known = EyeOf(vp, &eye);
        Widen(vp, g_fx, g_fy);
        std::memcpy(context + kViewProj, &vp, sizeof vp);
        g_prepare(context + kCuller, &vp, 1);  // as UpdateCameras does
        NoteLook(vp, eye, known);
    }
}

void DOcclusion(void* self) {
    if (arena::Here()) return reinterpret_cast<void (*)(void*)>(g_occlusion)(self);
    // Off (as in the lobby), Echo hides by the stock lobby's own sight data, with tasks that write the masks later. In the
    // table's level the table takes its place: the original does not run, or its tasks would write over ours.
    const bool on = g_occlusionOn() != 0;
    if (on) ShowAll(self);
    if (!HideUnseen(self) && !on) reinterpret_cast<void (*)(void*)>(g_occlusion)(self);
}

void* Resolve(void* lib, const Pin& p) {
    void* at = lib ? dlsym(lib, p.name) : nullptr;
    if (at == nullptr || reinterpret_cast<u64>(at) != g_bias + p.at) return nullptr;
    return p.first == 0 || *static_cast<const u32*>(at) == p.first ? at : nullptr;
}
template <class F>
bool Take(void* lib, const Pin& p, F& f) {
    f = reinterpret_cast<F>(Resolve(lib, p));
    return f != nullptr;
}
bool Hook(void* lib, const Pin& p, void* detour, void* volatile* original, const char* what) {
    void* at = Resolve(lib, p);
    if (at == nullptr) return log::Log("fullview: %s: the game's code differs", what), false;
    const hook::Result r = hook::Install(at, detour, const_cast<void**>(original));
    log::Log("fullview: %s: %s", what, r.ok ? "on" : r.reason.c_str());
    return r.ok;
}

}  // namespace

void ShowAll(void* system) {
    u8* self = static_cast<u8*>(system);
    u16 n = 0;
    void* masks = nullptr;
    std::memcpy(&n, self + kCount, 2);
    std::memcpy(&masks, self + kMasks, 8);
    if (masks != nullptr) std::memset(masks, 0xff, n * 2u);
    const u16 all = n != 0 ? 0xffff : 0;  // as the game's own update for an empty list
    std::memcpy(self + kSpaceMask, &all, 2);
}

u32 HidePieces(void* system, const Sight& sight, const std::vector<std::uint8_t>& seen, void (*sphere)(void*, u32, bool, float*), u32* matched, Probe* probe, Added added) {
    u8* self = static_cast<u8*>(system);
    u16 n = 0;
    u8 *masks = nullptr, *entries = nullptr;
    void* frustum = nullptr;
    std::memcpy(&n, self + kCount, 2);
    std::memcpy(&masks, self + kMasks, 8);
    std::memcpy(&entries, self + kEntries, 8);
    std::memcpy(&frustum, self + kFrustum, 8);
    if (masks == nullptr || entries == nullptr || frustum == nullptr) return 0;
    static std::vector<u32> hide;  // the caller holds the lock
    hide.clear();
    u32 found = 0;
    Probe p;
    p.listed = n;
    for (u32 i = 0; i < n; ++i) {
        u16 piece = 0, flags = 0;
        u32 handle = 0;
        std::memcpy(&piece, entries + i * 16, 2);
        std::memcpy(&flags, entries + i * 16 + 2, 2);
        std::memcpy(&handle, entries + i * 16 + 8, 4);
        if (piece >= added.first && added.count != 0) {
            if (piece < added.first + added.count) continue;
            piece = u16(piece - added.count);
        }
        if (piece >= sight.Pieces() || (handle & 0xffff) == 0xffff) continue;  // not the table's, or without a place
        float s[4];
        sphere(frustum, handle, (flags & kIsBox) != 0, s);
        p.boxes += (flags & kIsBox) != 0;
        ++p.inTable;
        if (!sight.Is(piece, s)) {
            if (p.inTable == found + 1) p.piece = piece, std::memcpy(p.sphere, s, sizeof s);
            continue;
        }
        ++found;
        if ((seen[piece / 8] >> (piece % 8) & 1) == 0) hide.push_back(i);
    }
    p.found = found;
    if (probe != nullptr && (found > probe->found || (probe->found == 0 && n > probe->listed))) *probe = p;
    if (found * 2 < sight.Pieces()) return 0;  // another level: a few of its pieces may lie where the table's do
    *matched += found;
    ShowAll(system);
    for (u32 i : hide) std::memset(masks + i * 2, 0, 2);
    return u32(hide.size());
}

std::size_t PlanDraw(u64 mesh, const void* data, u32* first, u32* count, Run* runs, bool* hidden) {
    const u64 now = Now();
    const int lobby = LobbyNow(now);
    const Blocks* blocks = lobby == kNoLobby ? nullptr : g_blocks[lobby].load(std::memory_order_acquire);
    *hidden = false;
    if (blocks == nullptr || now - g_looksAt.load(std::memory_order_relaxed) > kFresh)
        return 0;
    const u8* d = static_cast<const u8*>(data);
    if ((d[kIndexedFlag] & 2) == 0) return 0;
    std::memcpy(first, d + kFirstIndex, 4), std::memcpy(count, d + kIndices, 4);
    const Blocks::Draw* known = blocks->Find(mesh, *first, *count);
    if (known == nullptr) return 0;
    static thread_local std::vector<std::uint8_t> seen;
    {
        std::lock_guard<std::mutex> hold(g_looksMutex);
        if (g_looksLobby != lobby) return 0;
        seen = g_blocksSeen;
    }
    const std::size_t n = blocks->Runs(*known, seen, runs);
    *hidden = n == 0;
    return n;
}

bool Collect(u64 mesh, const void* set) {
    u32 first = 0, count = 0;
    Run runs[kMostRuns];
    bool hidden = false;
    const std::size_t n = PlanDraw(mesh, set, &first, &count, runs, &hidden);
    if (n == 0 && !hidden) return true;
    u32 drawn = 0;
    for (std::size_t i = 0; i < n; ++i) drawn += runs[i].count;
    g_trisAsked.fetch_add(count, std::memory_order_relaxed), g_trisLeft.fetch_add(count - drawn, std::memory_order_relaxed);
    if (hidden) return false;
    const u8* s = static_cast<const u8*>(set);
    u64 extras = 0, many = 0;
    std::memcpy(&extras, s + kExtras, 8), std::memcpy(&many, s + kExtraCount, 8);
    const u64 now = Now();
    std::lock_guard<std::mutex> hold(g_collectedMutex);
    if (g_collected.size() > 1024)
        for (auto it = g_collected.begin(); it != g_collected.end();) it = now - it->second.at > kFresh ? g_collected.erase(it) : std::next(it);
    g_collected[reinterpret_cast<u64>(set)] = {mesh, now};
    // The depth drawn first must be of the same triangles. Shadows have draws of their own, and stay whole.
    if ((s[kSetFlags] & kHasPrepass) != 0 && extras != 0 && s[kPrepass] < many) g_collected[extras + s[kPrepass] * kDrawDataSize] = {mesh, now};
    return true;
}

u64 MeshOf(const void* drawData) {
    std::lock_guard<std::mutex> hold(g_collectedMutex);
    const auto it = g_collected.find(reinterpret_cast<u64>(drawData));
    return it != g_collected.end() && Now() - it->second.at <= kFresh ? it->second.mesh : 0;
}

Unseen UnseenMeshes(const void* scene, std::vector<u64>* hidden) {
    hidden->clear();
    const u64 now = Now(), self = reinterpret_cast<u64>(scene);
    int lobby = LobbyNow(now);
    if (lobby == kNoLobby && MayBePlain()) lobby = kPlain;  // its hologram, if this is it, says so below
    const Movers* movers = lobby == kNoLobby ? nullptr : g_movers[lobby].load(std::memory_order_acquire);
    if (movers == nullptr) return Unseen::kNone;
    u64 resource = 0, name = 0, meshes = 0, count = 0;
    float place[3];
    // The scene itself is being drawn, so it is there. A guarded read is a system call: only for what stands where a part does.
    std::memcpy(place, reinterpret_cast<const void*>(self + kScenePlace), sizeof place);
    if (!movers->AnyAt(place)) return Unseen::kNone;
    std::memcpy(&resource, reinterpret_cast<const void*>(self + kSceneResource), 8);
    if (resource == 0 || !guard::TryRead(resource + kResourceName, &name, 8)) return Unseen::kNone;
    const auto [a, b] = movers->Rows(name, place);
    if (a == b) return Unseen::kNone;
    if (lobby == kPlain) g_plainAt.store(now, std::memory_order_relaxed);
    std::memcpy(&meshes, reinterpret_cast<const void*>(self + kSceneMeshes), 8);
    std::memcpy(&count, reinterpret_cast<const void*>(self + kSceneMeshCount), 8);
    static thread_local std::vector<Look> looks;
    {
        std::lock_guard<std::mutex> hold(g_looksMutex);
        if (g_looksLobby != lobby) return Unseen::kNone;
        looks = g_looks;
    }
    DropOld(&looks, now);
    bool whole = false;
    for (std::size_t i = a; i < b; ++i) {
        if (movers->Seen(i, looks.data(), looks.size())) continue;
        whole |= movers->Mesh(i) == kWholeModel;
        if (movers->Mesh(i) < count) hidden->push_back(meshes + movers->Mesh(i) * kMeshSize);
    }
    g_partsAsked.fetch_add(u32(b - a), std::memory_order_relaxed);
    g_partsHidden.fetch_add(whole ? u32(b - a) : u32(hidden->size()), std::memory_order_relaxed);
    if (whole || (hidden->size() == count && count != 0)) return Unseen::kAll;
    return hidden->empty() ? Unseen::kNone : Unseen::kSome;
}

int View(float* eye) {
    for (int i = 0; i < 3; ++i) eye[i] = g_view[i].load(std::memory_order_relaxed);
    return g_hiddenNow.exchange(-1, std::memory_order_relaxed);
}

void SetSightSource(std::string (*source)()) { g_source = source; }
void SetCombatSource(std::string (*source)()) { g_combatSource = source; }
void SetMoversSource(std::string (*source)()) { g_moversSource[kChristmas] = source; }
void SetBlocksSource(std::string (*source)()) { g_blocksSource[kChristmas] = source; }
void SetPlainSources(std::string (*movers)(), std::string (*blocks)(), bool (*isChristmas)()) {
    g_moversSource[kPlain] = movers, g_blocksSource[kPlain] = blocks, g_isChristmas = isChristmas;
}

void SetPlainForTest(const Movers* movers, const Blocks* blocks, bool (*isChristmas)()) {
    g_movers[kPlain].store(movers), g_blocks[kPlain].store(blocks);
    g_isChristmas = isChristmas;
    g_levelAt.store(0), g_plainAt.store(0), g_looks.clear(), g_looksLobby = kNoLobby;
}
void LookForTest(const Matrix& view, float x, float y, float z) { NoteLook(view, {x, y, z}, true); }

void SetBlocksForTest(const Blocks* blocks, std::vector<Look> looks, bool level) {
    g_blocks[kChristmas].store(blocks), g_looksLobby = kChristmas;
    g_looks = std::move(looks);
    JoinBlocks();
    g_looksAt.store(g_looks.empty() ? 0 : Now());
    g_levelAt.store(level ? Now() : 0);
}

void SetAddedToCombat(Added added) { g_addedCount.store(0), g_addedFirst.store(added.first), g_addedCount.store(added.count); }

bool HideCombatForTest(void* system, std::string (*source)(), float x, float y, float z, bool lobby, void (*place)(std::uint32_t handle, float* sphere)) {
    static void (*s_place)(std::uint32_t, float*);
    s_place = place;
    g_sphere = [](void*, u64 handle) {
        Sphere s;
        return s_place(u32(handle), s.v), s;
    };
    std::lock_guard<std::mutex> hold(g_mutex);
    g_combatSource = source, g_blind = false, g_eyes.assign(1, {x, y, z});
    g_levelAt.store(lobby ? Now() : 0);
    return HideCombat(system);
}

void SetForTest(const Movers* movers, std::vector<Look> looks, bool level) {
    g_movers[kChristmas].store(movers), g_looksLobby = kChristmas;
    for (Look& l : looks) l.at = Now();
    g_looks = std::move(looks);
    g_levelAt.store(level ? Now() : 0);
}

void Install(void* lib, std::uint64_t bias, const std::string& root) {
    if (!switches::Decide(root, "fullview").stageB) return log::Log("fullview: off (evr-off-fullview or evr-look-fullview)");
    g_bias = bias;
    if (g_source != nullptr && Take(lib, kBox, g_box)) Take(lib, kSphere, g_sphere);
    if (Take(lib, kOcclusionOn, g_occlusionOn)) Hook(lib, kOcclusion, reinterpret_cast<void*>(&DOcclusion), &g_occlusion, "no occlusion test");
    if (Take(lib, kPrepare, g_prepare) && Take(lib, kProjection, g_projection) && Take(lib, kViewports, g_viewports) && Take(lib, kVr, g_vr))
        Hook(lib, kCameras, reinterpret_cast<void*>(&DCameras), &g_cameras, "the culling view holds both eyes");
    else
        log::Log("fullview: the culling view stays: the game's code differs");
    if (g_cameras == nullptr || g_occlusion == nullptr || g_moversSource[kChristmas] == nullptr) return;
    if (Resolve(lib, kActorMeshes) == nullptr) return log::Log("fullview: lights and hologram are drawn whole: the game's code differs");
    // Both are called through the game's import table. The mesh first: without the other it changes nothing.
    g_actorMeshes = Resolve(lib, kActorMeshes);
    void* before = dlsym(lib, kMeshRender);
    if (before == nullptr) return;
    g_meshRender = before;
    hook::Result r = hook::HookImport("libr15.so", kMeshRender, reinterpret_cast<void*>(&DMeshRender), &before);
    if (r.ok) g_meshRender = before, r = hook::HookImport("libr15.so", kActorMeshes.name, reinterpret_cast<void*>(&DActorMeshes), &before);
    if (r.ok) g_actorMeshes = before;
    log::Log("fullview: parts of lights and hologram: %s", r.ok ? "on" : r.reason.c_str());
    if (!r.ok || g_blocksSource[kChristmas] == nullptr) return;
    void *copies = dlsym(lib, kMeshCopies), *draw = dlsym(lib, kDraw), *collect = dlsym(lib, kCollect);
    if (copies == nullptr || draw == nullptr || collect == nullptr) return log::Log("fullview: large models are drawn whole: a function is missing");
    g_meshCopies = copies;
    r = hook::HookImport("libr15.so", kMeshCopies, reinterpret_cast<void*>(&DMeshCopies), &before);
    if (!r.ok) return log::Log("fullview: large models are drawn whole: %s", r.reason.c_str());
    g_meshCopies = before, g_collect = collect;
    r = hook::HookImport("libr15.so", kCollect, reinterpret_cast<void*>(&DCollect), &before);
    if (!r.ok) return log::Log("fullview: large models are drawn whole: %s", r.reason.c_str());
    g_collect = before, g_draw = draw;  // g_draw is what turns the blocks on
    r = hook::ChainImport("libr15.so", kDraw, reinterpret_cast<void*>(&DDraw), &before);
    if (r.ok) g_draw = before;
    else g_blocksSource[kChristmas] = g_blocksSource[kPlain] = nullptr, log::Log("fullview: large models are drawn whole: %s", r.reason.c_str());
}

}  // namespace evr::quest::fullview
