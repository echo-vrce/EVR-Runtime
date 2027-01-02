// The effect hooks (PC), from our own reading of echovr.exe (sha256 b6d08277...).
//
//   0x14062d920  CParticleEffectNode3D::OnSimulationAfter(effect, dt)  every frame, on the game's worker threads
//   0x141286d30  CCreateParticleEffectNode::ResolveAttachment(node, data)
//   0x141287c60  CSpawnParticleEffectNode::ResolveAttachment(node, data)
//   0x140128b20  is the component a handle names there (looks it up again when actors changed)
//   0x14103abd0  CParticleEffectManager::Update  takes away every effect whose mode is 2
//   0x141031910  CParticleEffectManager::Free(manager, effect)  walks the effect's handles (0x140633630, 0x140632ab0)
#include <windows.h>

#include <atomic>
#include <cstdint>

#include "effects/effects.h"
#include "effects/stray_effects.h"
#include "evr/core.h"

namespace evr_effects {
namespace {

constexpr std::uint64_t kUpdateVA = 0x14062D920, kCreateAttachVA = 0x141286D30, kSpawnAttachVA = 0x141287C60, kLiveVA = 0x140128B20,
                        kFreeVA = 0x141031910;
constexpr std::uint8_t kUpdateCode[] = {0x48, 0x89, 0x74, 0x24, 0x20, 0x55, 0x48, 0x8D, 0x6C, 0x24, 0x90, 0x48,
                                        0x81, 0xEC, 0x70, 0x01, 0x00, 0x00, 0x80, 0xB9, 0x27, 0x03, 0x00, 0x00};
constexpr std::uint8_t kCreateAttachCode[] = {0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41,
                                              0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xAC, 0x24, 0xE8, 0xFA, 0xFF};
constexpr std::uint8_t kSpawnAttachCode[] = {0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53,
                                             0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D};
constexpr std::uint8_t kLiveCode[] = {0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B,
                                      0xF9, 0xE8, 0x6E, 0x3D, 0xFF, 0xFF, 0x48, 0x83, 0x3F, 0x00, 0x74, 0x41};

constexpr std::uint8_t kFreeCode[] = {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x6C, 0x24, 0x20, 0x48, 0x89,
                                      0x54, 0x24, 0x10, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48};

// The effect: its handles' list at 0, its resource (the id at +0x38) at 0x10, then:
constexpr std::size_t kResource = 0x10, kTarget = 0x2D0, kAttach = 0x324, kMode = 0x325;
constexpr std::size_t kNodeEffect = 0x10;  // a script node's handle

using UpdateFn = void (*)(std::uint8_t* effect, float dt);
using AttachFn = void (*)(std::uint8_t* node, const void* data);
using LiveFn = int (*)(void* component);
using FreeFn = void (*)(void* manager, std::uint8_t* effect);

UpdateFn g_update = nullptr;
AttachFn g_createAttach = nullptr, g_spawnAttach = nullptr;
LiveFn g_live = nullptr;
FreeFn g_free = nullptr;
std::atomic<int> g_logLeft{40}, g_cutLogLeft{10};
StrayEffects g_strays;

std::uint64_t Name(const std::uint8_t* effect) {
  const auto resource = Word(effect, kResource);
  return resource != 0 ? Word(reinterpret_cast<const void*>(resource), 0x38) : 0;
}

void UpdateHook(std::uint8_t* effect, float dt) {
  State s;
  s.attached = effect[kAttach] != 0;
  if (s.attached) {
    s.hasTarget = Word(effect, kTarget) != 0;
    s.live = s.hasTarget && g_live(effect + kTarget) != 0;
    s.held = Word(effect, 0) != 0;
  }
  switch (g_strays.Judge(effect, s, GetTickCount64())) {
    case Verdict::Play:
      return g_update(effect, dt);
    case Verdict::Wait:
      return;
    case Verdict::Remove:
      if (effect[kMode] != kRemoveMark && g_logLeft.load() > 0 && g_logLeft.fetch_sub(1) > 0)
        evr::Log(evr::LogLevel::Info, "[EVR.EFFECTS] effect %016llx removed: the actor it follows is %s",
                 static_cast<unsigned long long>(Name(effect)), s.hasTarget ? "gone" : "not there");
      effect[kMode] = kRemoveMark;
  }
}

bool SafeRead(std::uint64_t at, void* out, std::size_t bytes) {
  SIZE_T got = 0;
  return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(at), out, bytes, &got) != 0 && got == bytes;
}

void FreeHook(void* manager, std::uint8_t* effect) {
  if (effect != nullptr && CutStaleHandles(effect, SafeRead) && g_cutLogLeft.load() > 0 && g_cutLogLeft.fetch_sub(1) > 0)
    evr::Log(evr::LogLevel::Info, "[EVR.EFFECTS] effect %016llx: its script's memory was gone, the game was kept from following it",
             static_cast<unsigned long long>(Name(effect)));
  g_free(manager, effect);
}

// The game found no actor: say "follows something" with nothing to follow, which UpdateHook takes away unseen.
void After(std::uint8_t* node, bool follows) {
  auto* effect = reinterpret_cast<std::uint8_t*>(Word(node, kNodeEffect));
  if (!follows || effect == nullptr || effect[kAttach] != 0) return;
  *reinterpret_cast<std::uint64_t*>(effect + kTarget) = 0;
  effect[kAttach] = 1;
}

void CreateAttachHook(std::uint8_t* node, const void* data) {
  g_createAttach(node, data);
  After(node, CreateFollows(data));
}

void SpawnAttachHook(std::uint8_t* node, const void* data) {
  g_spawnAttach(node, data);
  After(node, SpawnFollows(data));
}

}  // namespace

void Install() {
  void* live = evr::ResolveVA(kLiveVA);
  if (live == nullptr || !evr::CheckBytes(live, kLiveCode, sizeof(kLiveCode))) {
    evr::Log(evr::LogLevel::Warning, "[EVR.EFFECTS] off: the game's code differs");
    return;
  }
  g_live = reinterpret_cast<LiveFn>(live);
  // Without this one the next must not take effects away: freeing one whose script's memory is gone can crash the game.
  if (!evr::HookVA(kFreeVA, kFreeCode, reinterpret_cast<void*>(&FreeHook), reinterpret_cast<void**>(&g_free), "Effect's end")) return;
  // The two others only mark effects for this one.
  if (!evr::HookVA(kUpdateVA, kUpdateCode, reinterpret_cast<void*>(&UpdateHook), reinterpret_cast<void**>(&g_update), "Effect update")) return;
  evr::HookVA(kCreateAttachVA, kCreateAttachCode, reinterpret_cast<void*>(&CreateAttachHook), reinterpret_cast<void**>(&g_createAttach),
              "Created effect's attachment");
  evr::HookVA(kSpawnAttachVA, kSpawnAttachCode, reinterpret_cast<void*>(&SpawnAttachHook), reinterpret_cast<void**>(&g_spawnAttach),
              "Spawned effect's attachment");
}

}  // namespace evr_effects
