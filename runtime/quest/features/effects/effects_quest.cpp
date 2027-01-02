#include "features/effects/effects_quest.h"

#include <dlfcn.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include "effects/stray_effects.h"
#include "features/effects/effect_load_quest.h"
#include "game/switches.h"
#include "hook/import_hook.h"
#include "log/log.h"

namespace evr::quest::effects {
namespace {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using evr_effects::Verdict;
using evr_effects::Word;

struct Pin {
    const char* mangled;
    u64 vaddr;
    u32 code[2];
};
// libr15.so, READ 2026-12-24. The game calls the first three through its import table.
constexpr Pin kUpdate{"_ZN10NRadEngine21CParticleEffectNode3D17OnSimulationAfterEf", 0x194f320, {0xd103c3ff, 0x6d0b23e9}};
constexpr Pin kCreate{"_ZN10NRadEngine25CCreateParticleEffectNode17ResolveAttachmentERKNS_29SCreateParticleEffectNodeDataE", 0x2635e40,
                      {0xa9bb6bfc, 0xa90163f9}};
constexpr Pin kSpawn{"_ZN10NRadEngine24CSpawnParticleEffectNode17ResolveAttachmentERKNS_28SSpawnParticleEffectNodeDataE", 0x2734edc,
                     {0xf81b0ffc, 0xa90163f9}};
// CParticleEffectManager::Free calls it through the import table too.
constexpr Pin kUnload{"_ZN10NRadEngine21CParticleEffectNode3D17UnloadAndShutdownEv", 0x194f9f4, {0xa9bf7bf3, 0xf9400008}};
constexpr Pin kFindTransform{"_ZNK10NRadEngine16CComponentHandleINS_12CTransformCSEE12RefreshCacheEv", 0x123aab8, {0, 0}};
constexpr Pin kFindModel{"_ZNK10NRadEngine16CComponentHandleINS_8CModelCSEE12RefreshCacheEv", 0x1213e00, {0, 0}};

// CParticleEffectNode3D: its handles' list at 0, its resource (the id at +0x38) at 0x10, then:
constexpr std::size_t kResource = 0x10, kTarget = 0x350, kAttach = 0x3a4, kMode = 0x3a5;
constexpr std::size_t kSystem = 0x40, kHandle = 0x48;  // in the target: the component system found, and the component in it
constexpr std::size_t kIsLive = 0x1d0;                 // CComponentSystem's method
constexpr u8 kFollowsTransform = 1;                    // 2 to 4: a model, a joint, a reference point
constexpr std::size_t kNodeEffect = 0x10;              // a script node's handle

Game g_game;
std::atomic<int> g_logLeft{40}, g_cutLogLeft{10};
std::atomic<bool> g_arena{false};
evr_effects::StrayEffects g_strays;

u64 NowMs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<u64>(t.tv_sec) * 1000 + static_cast<u64>(t.tv_nsec) / 1000000;
}

bool SafeRead(u64 at, void* out, std::size_t n) {
    iovec l{out, n}, r{reinterpret_cast<void*>(at), n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == static_cast<ssize_t>(n);
}

// As OnSimulationAfter asks.
bool Live(u8* effect) {
    u8* target = effect + kTarget;
    (effect[kAttach] == kFollowsTransform ? g_game.findTransform : g_game.findModel)(target);
    void* system = reinterpret_cast<void*>(Word(target, kSystem));
    if (system == nullptr) return false;
    const auto isLive = reinterpret_cast<int (*)(void*, u32)>(Word(*static_cast<void**>(system), kIsLive));
    return isLive(system, static_cast<u32>(Word(target, kHandle))) != 0;
}

u64 Name(const u8* effect) {
    const u64 resource = Word(effect, kResource);
    return resource != 0 ? Word(reinterpret_cast<const void*>(resource), 0x38) : 0;
}

// The game found no actor: say "follows something" with nothing to follow, which Update takes away unseen.
void After(u8* node, bool follows) {
    u8* effect = reinterpret_cast<u8*>(Word(node, kNodeEffect));
    if (!follows || effect == nullptr || effect[kAttach] != 0) return;
    *reinterpret_cast<u64*>(effect + kTarget) = 0;
    effect[kAttach] = kFollowsTransform;
}

void* Resolve(void* lib, u64 bias, const Pin& p) {
    void* at = lib != nullptr ? dlsym(lib, p.mangled) : nullptr;
    if (at == nullptr || reinterpret_cast<u64>(at) != bias + p.vaddr) return nullptr;
    const u32* code = static_cast<const u32*>(at);
    return p.code[0] == 0 || (code[0] == p.code[0] && code[1] == p.code[1]) ? at : nullptr;
}

template <class F>
bool HookCall(const Pin& p, F ours, F* next) {
    void* before = nullptr;
    const hook::Result r = hook::HookImport("libr15.so", p.mangled, reinterpret_cast<void*>(ours), &before);
    if (!r.ok) log::Log("effects: %s: %s", p.mangled, r.reason.c_str());
    else *next = reinterpret_cast<F>(before);
    return r.ok;
}

}  // namespace

void SetForTest(const Game& g) { g_game = g; }

void InArena(bool arena) {
    if (g_arena.exchange(arena) != arena && arena) log::Log("effects: Echo Arena: none of EchoCombat's");
}

void Update(u8* effect, float dt) {
    // The Quest game makes no particle effect (its CreateEffect does nothing), so each one here is EchoCombat's.
    if (g_arena.load(std::memory_order_relaxed)) {
        effect[kMode] = evr_effects::kRemoveMark;
        return;
    }
    evr_effects::State s;
    s.attached = effect[kAttach] != 0;
    if (s.attached) {
        s.hasTarget = Word(effect, kTarget) != 0;
        s.live = s.hasTarget && Live(effect);
        s.held = Word(effect, 0) != 0;
    }
    switch (g_strays.Judge(effect, s, NowMs())) {
        case Verdict::Play: return g_game.update(effect, dt);
        case Verdict::Wait: return;
        case Verdict::Remove:
            if (effect[kMode] != evr_effects::kRemoveMark && g_logLeft.load() > 0 && g_logLeft.fetch_sub(1) > 0)
                log::Log("effects: %016llx removed: the actor it follows is %s", static_cast<unsigned long long>(Name(effect)),
                         s.hasTarget ? "gone" : "not there");
            effect[kMode] = evr_effects::kRemoveMark;
    }
}

void CreateAttach(u8* node, const void* data) {
    g_game.createAttach(node, data);
    After(node, evr_effects::CreateFollows(data));
}

void SpawnAttach(u8* node, const void* data) {
    g_game.spawnAttach(node, data);
    After(node, evr_effects::SpawnFollows(data));
}

u32 Unload(u8* effect) {
    if (effect != nullptr && evr_effects::CutStaleHandles(effect, SafeRead) && g_cutLogLeft.load() > 0 && g_cutLogLeft.fetch_sub(1) > 0)
        log::Log("effects: %016llx: its script's memory was gone, the game was kept from following it",
                 static_cast<unsigned long long>(Name(effect)));
    return g_game.unload(effect);
}

bool Install(void* lib, u64 bias, const std::string& root) {
    const switches::Decision sw = switches::Decide(root, "effects");
    log::Log("effects: stage %s", switches::StageText("effects", sw).c_str());
    if (!sw.stageB) return false;
    InstallLoad(lib, bias);  // stands on its own
    void* update = Resolve(lib, bias, kUpdate);
    void* create = Resolve(lib, bias, kCreate);
    void* spawn = Resolve(lib, bias, kSpawn);
    void* unload = Resolve(lib, bias, kUnload);
    void* transform = Resolve(lib, bias, kFindTransform);
    void* model = Resolve(lib, bias, kFindModel);
    if (!update || !create || !spawn || !unload || !transform || !model) {
        log::Log("effects: off: the game's code differs");
        return false;
    }
    g_game.update = reinterpret_cast<decltype(g_game.update)>(update);  // until each hook has its own
    g_game.createAttach = reinterpret_cast<decltype(g_game.createAttach)>(create);
    g_game.spawnAttach = reinterpret_cast<decltype(g_game.spawnAttach)>(spawn);
    g_game.findTransform = reinterpret_cast<decltype(g_game.findTransform)>(transform);
    g_game.findModel = reinterpret_cast<decltype(g_game.findModel)>(model);
    g_game.unload = reinterpret_cast<decltype(g_game.unload)>(unload);
    // Without this one the first must not take effects away: freeing one whose script's memory is gone crashes the game.
    if (!HookCall(kUnload, &Unload, &g_game.unload)) return false;
    // The two others only mark effects for the first.
    if (!HookCall(kUpdate, &Update, &g_game.update)) return false;
    const bool created = HookCall(kCreate, &CreateAttach, &g_game.createAttach), spawned = HookCall(kSpawn, &SpawnAttach, &g_game.spawnAttach);
    log::Log("effects: on%s", created && spawned ? "" : ", in part");
    return true;
}

}  // namespace evr::quest::effects
