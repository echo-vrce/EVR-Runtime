// Particle effects end when the actor they follow is gone, instead of playing on at 0,0,0 (runtime/src/effects/stray_effects.h,
// the rule PC uses). README.md. On by default; off with <root>/evr-off-effects.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::effects {

/// Hooks libr15's own calls. False: it stays as it is (switched off, or not the known game library).
bool Install(void* libr15, std::uint64_t bias, const std::string& root);

/// In Echo Arena every particle effect is taken away: all of them are EchoCombat's, the Quest game itself makes none.
void InArena(bool arena);

struct Game {
    void (*update)(std::uint8_t* effect, float dt) = nullptr;
    void (*createAttach)(std::uint8_t* node, const void* data) = nullptr;
    void (*spawnAttach)(std::uint8_t* node, const void* data) = nullptr;
    void (*findTransform)(void* target) = nullptr;  // looks the followed component up again when actors changed
    void (*findModel)(void* target) = nullptr;
    std::uint32_t (*unload)(std::uint8_t* effect) = nullptr;
};
void SetForTest(const Game& g);
void Update(std::uint8_t* effect, float dt);  // the hooks' bodies
void CreateAttach(std::uint8_t* node, const void* data);
void SpawnAttach(std::uint8_t* node, const void* data);
std::uint32_t Unload(std::uint8_t* effect);

}  // namespace evr::quest::effects
