// Echo Arena is drawn as stock Echo draws it: every hook in the game's drawing asks here first and then only passes the call on.
// Header-only, for the features' own tests.
#pragma once

#include <atomic>

namespace evr::quest::arena {

inline std::atomic<bool> g_inArena{false};  // written by arena::Tick, on the game thread
inline std::atomic<bool> g_inLobby{false};  // written by arena::OnFrame, on the game thread

/// An Echo Arena level is loaded and no lobby is.
inline bool Here() { return g_inArena.load(std::memory_order_relaxed); }
/// A lobby is loaded, and no match.
inline bool InLobby() { return g_inLobby.load(std::memory_order_relaxed); }

}  // namespace evr::quest::arena
