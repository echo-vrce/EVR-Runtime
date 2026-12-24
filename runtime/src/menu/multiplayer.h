// Is the game's multiplayer running? With -spectatorstream or -mp the main menu begins it by itself, right after sign-in,
// while the menu still stands. The home page begins it again whenever it comes back (a pop-up closes), and the game does
// not check: it starts over on top of the running session and crashes (2026-12-22: SKIP on the update panel in
// -spectatorstream, "Beginning multiplayer" twice, then an access violation in 0x1401bfb42).
#pragma once

#include <cstdint>

#include "evr/core.h"

namespace evr_multiplayer {

inline constexpr std::uintptr_t kNetGameOffset = 0x8518;  // CR15Game -> CR15NetGame, whose first word is its state
// CR15NetGame's states (names at 0x14016d370): below 0 errors, 0 logged out, 1 loading root, 2 logging in, 3 logged in,
// 4 loading global, 5 lobby, then servers, levels and matches. Leaving multiplayer sets 3.
inline constexpr std::int32_t kLoadingGlobal = 4;

inline bool Running(std::int32_t state) { return state >= kLoadingGlobal; }

/// `game` is the CR15Game. False when it cannot be read.
inline bool RunningIn(std::uintptr_t game) {
  if (game == 0 || !evr::IsReadable(reinterpret_cast<const void*>(game + kNetGameOffset), 8)) return false;
  const auto* net = *reinterpret_cast<const std::int32_t* const*>(game + kNetGameOffset);
  return net != nullptr && evr::IsReadable(net, 4) && Running(*net);
}

/// The same from one of the game's spaces ([space + 8] is the game).
inline bool RunningInSpace(std::uint64_t space) {
  if (space == 0 || !evr::IsReadable(reinterpret_cast<const void*>(space + 8), 8)) return false;
  return RunningIn(*reinterpret_cast<const std::uintptr_t*>(space + 8));
}

/// Makes the menu's "begin multiplayer" do nothing while multiplayer runs.
void Install();

}  // namespace evr_multiplayer
