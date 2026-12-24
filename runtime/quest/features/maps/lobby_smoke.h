// The two puffs of smoke of the Christmas lobby, taken out as the lobby loads. Pure logic (tests/test_maps.cpp).
//
// The pack's CParticleEffectCR for the lobby holds 20 effects, the normal lobby's 4. Two of the new ones are a cloud of
// smoke that belongs to the train: always simulated and drawn, also where no train is seen. An effect whose resource is
// ~0 is one the game itself skips (CParticleEffectCS::InitParticleEffectCI, libr15+0x166294c), so nothing is removed and
// every number a script may hold stays right.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace evr::quest::maps {

constexpr uint64_t kEffectsType = 0x8ee04a8fa8b1cdb0ULL;  // CParticleEffectCR, as the running game names it; files add "Android"
constexpr uint64_t kSmoke = 0x1895ea1b9d1c0299ULL;
constexpr std::size_t kEffectsAt = 56, kEffectSize = 152, kEffectResource = 0x20;

/// How many effects were turned off in `out`, a copy of the table. 0: not the known layout or no smoke, `out` is empty.
inline int WithoutSmoke(const void* table, std::size_t size, std::vector<unsigned char>* out) {
    out->clear();
    const auto* t = static_cast<const unsigned char*>(table);
    uint32_t bytes = 0, count = 0;
    if (size < kEffectsAt) return 0;
    std::memcpy(&bytes, t + 8, 4), std::memcpy(&count, t + 40, 4);
    if (count > 4096 || bytes != count * kEffectSize || size < kEffectsAt + bytes) return 0;
    int n = 0;
    for (std::size_t at = kEffectsAt + kEffectResource; at < kEffectsAt + bytes; at += kEffectSize) {
        uint64_t id = 0;
        std::memcpy(&id, t + at, 8);
        if (id != kSmoke) continue;
        if (n++ == 0) out->assign(t, t + size);
        std::memset(out->data() + at, 0xff, 8);
    }
    return n;
}

}  // namespace evr::quest::maps
