// Echo freezes when a new effect loads while another thread ends one: README.md, "The loading that never ended".
#pragma once

#include <cstdint>

namespace evr::quest::effects {

struct LoadGame {
    std::uint32_t (*load)(std::uint8_t* effect, std::uint64_t name) = nullptr;  // CParticleEffectNode3D::Load
    bool (*ready)(std::uint64_t name) = nullptr;                                 // is this effect's file loaded?
    std::uint64_t allocReturn = 0;  // where Load returns to in CParticleEffectManager::Alloc
    unsigned waitMs = 500;          // a second loading waits this long for the first
};

/// Hooks libr15's own call. False: it stays as it is (not the known game library).
bool InstallLoad(void* libr15, std::uint64_t bias);

void SetLoadForTest(const LoadGame& g);
/// The hook. Goes to LoadFree with the manager, which Alloc keeps in x19, and the address it returns to.
extern "C" void EvrEffectLoad();

struct Loaded {
    std::uint64_t error;
    std::uint64_t fail;  // not 0: Alloc is to go on where it gives the effect up
};
extern "C" Loaded EvrEffectLoadFree(std::uint8_t* effect, std::uint64_t name, std::uint8_t* manager, std::uint64_t returnsTo);

}  // namespace evr::quest::effects
