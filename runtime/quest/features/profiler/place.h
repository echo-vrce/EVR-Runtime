// Where the player is, from the levels the game has loaded (CR15Game's two gamespace tables). Game thread only.
#pragma once

#include <cstddef>
#include <cstdint>

#include "crash/guard.h"
#include "features/profiler/profile_rules.h"

namespace evr::quest::profiler {

inline constexpr std::size_t kMaxLevels = 64;

/// The symbols of the loaded levels; how many. `game` is the CR15Game. Every read is guarded.
inline std::size_t ReadLevels(guard::Site& site, std::uint64_t game, std::uint64_t (&levels)[kMaxLevels]) {
    std::size_t n = 0;
    constexpr std::uint64_t kTabs[2][2] = {{0x1f48, 0x1f78}, {0x1f88, 0x1fb8}};  // table, count
    for (const auto& t : kTabs) {
        std::uint64_t tab = 0, count = 0;
        if (!guard::Read(site, game + t[0], &tab, 8) || !guard::Read(site, game + t[1], &count, 8)) break;
        if (tab == 0 || count > 64) continue;
        for (std::uint64_t i = 0; i < count && n < kMaxLevels; ++i) {
            std::uint64_t gs = 0, owner = 0;
            if (!guard::Read(site, tab + i * 16 + 8, &gs, 8) || gs == 0) continue;
            if (!guard::Read(site, gs + 8, &owner, 8) || owner != game) continue;
            if (guard::Read(site, gs + 0x58, &levels[n], 8)) ++n;
        }
    }
    return n;
}

inline evr::profile::Place LookAtLevels(guard::Site& site, std::uint64_t game) {
    std::uint64_t levels[kMaxLevels];
    return evr::profile::PlaceOf(levels, ReadLevels(site, game, levels));
}

}  // namespace evr::quest::profiler
