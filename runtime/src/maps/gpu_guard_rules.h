// maps/gpu_guard_rules.h: the Christmas lobby off after it hung this GPU. Some Radeon cards hang ("DXGI_ERROR_DEVICE_HUNG")
// on the Christmas lobby's first frame, every time (2026-12-21, RX 6950 XT), while the stock lobby runs. When the
// graphics device is lost while the game is in the Christmas lobby (not in a match after it), the installed lobby map is
// remembered (its size and time, and which of the runtime's own fixes it had: kGpuFix); while that same map is installed
// the lobby is the stock one. A new map or a new fix in the runtime, which may cure it, gets another go. Pure logic (tests/maps/test_gpu_guard.cpp); the file and the hook are in lobby_ask_pc.cpp
// and core/gpu_lost_pc.cpp.
//
// plugins\echomaps\gpu-guard.json: {"christmas_off_for": "<map key>", "reason": "<why>"}
#pragma once

#include <cstdint>
#include <string>

#include <nlohmann/json.hpp>

namespace evr_maps {

struct GpuGuard {
  std::string off_for;  // the lobby map key the Christmas lobby is off for; empty: not off
  std::string reason;
};

/// Raise with every change to the runtime meant to stop the hang, so cards it hung on try the Christmas lobby again.
/// 2: needless non-uniform lookups taken out of its shaders (core/shader_uniform.h).
/// 3: constant buffers the game does not pass read as zeros (core/root_args.h).
/// 4: two snowball shaders read lighting records of the game's size (core/shader_records.h).
/// 5: memory after the upload heaps, for a light without a shadow (core/gpu_memory.h).
/// 6: the third snowball shader reads records of the game's size, light numbers are limited (core/shader_uniform.h).
constexpr int kGpuFix = 6;

/// What the installed lobby map is: changes whenever a new one is put in, and with kGpuFix.
inline std::string LobbyMapKey(std::uint64_t size, std::uint64_t writeTime) {
  if (size == 0) return {};
  return std::to_string(size) + " " + std::to_string(writeTime) + " fix " + std::to_string(kGpuFix);
}

/// Whether the Christmas lobby stays off for the map installed now.
inline bool ChristmasOff(const GpuGuard& g, const std::string& mapKey) {
  return !g.off_for.empty() && g.off_for == mapKey;
}

/// Whether a line of the map loader's log says a level to play in other than the lobby is about to load, so the lobby is
/// gone: "loader.session fire level=mpl_arena_a origin=api class=play-stock". Menus are class=session, lobby wings inherit.
inline bool LeavesLobby(const std::string& line) {
  const std::string kLevel = "loader.session fire level=";
  const std::size_t at = line.find(kLevel);
  return at != std::string::npos && line.find(" class=play-") != std::string::npos &&
         line.compare(at + kLevel.size(), 13, "mpl_lobby_b2 ") != 0;
}

/// The graphics device was lost. `christmasLoaded`: the game is in the Christmas lobby.
inline GpuGuard AfterDeviceLost(GpuGuard g, bool christmasLoaded, const std::string& mapKey, const std::string& reason) {
  if (!christmasLoaded || mapKey.empty()) return g;
  return {mapKey, reason};
}

inline GpuGuard ReadGpuGuard(const std::string& text) {
  GpuGuard g;
  try {
    const nlohmann::json j = nlohmann::json::parse(text);
    if (!j.is_object()) return g;
    if (j.contains("christmas_off_for") && j["christmas_off_for"].is_string()) g.off_for = j["christmas_off_for"];
    if (j.contains("reason") && j["reason"].is_string()) g.reason = j["reason"];
  } catch (const nlohmann::json::exception&) {
  }
  return g;
}

inline std::string WriteGpuGuard(const GpuGuard& g) {
  nlohmann::json j = nlohmann::json::object();
  j["christmas_off_for"] = g.off_for;
  j["reason"] = g.reason;
  return j.dump(1) + "\n";
}

}  // namespace evr_maps
