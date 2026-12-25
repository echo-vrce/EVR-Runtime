// core/plugin_guard.h: what the plugin guard (crashlog_pc.cpp) decides from paths and bytes: which modules are plugins,
// where a jump leads, and how a plugin's hook is switched off without touching anyone else's.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace evr::plugin_guard {

enum class Kind {
  kGame,     // echovr.exe or a module of EVR-Runtime: a crash there is the game's own
  kPlugin,   // from a "plugins" folder, the game's or another app's (Spark injects EchoReplay from its own)
  kSystem,   // Windows, or beside echovr.exe: passed over
  kForeign,  // anything else: a plugin when it has hooked the game's code, else passed over (overlays, VR runtimes)
};

/// All paths in lower case, with backslashes; the folders end in one.
inline Kind KindOf(const char* path, const char* exe, const char* gameDir, const char* windowsDir) {
  if (std::strcmp(path, exe) == 0) return Kind::kGame;
  if (const char* at = std::strstr(path, "\\plugins\\"))
    return std::strncmp(at + 9, "versions\\", 9) == 0 ? Kind::kGame : Kind::kPlugin;
  if (windowsDir[0] != 0 && std::strncmp(path, windowsDir, std::strlen(windowsDir)) == 0) return Kind::kSystem;
  if (gameDir[0] != 0 && std::strncmp(path, gameDir, std::strlen(gameDir)) == 0) return Kind::kSystem;
  return Kind::kForeign;
}

/// Copies `n` bytes at `address` to `out`; false when they can't be read.
using ReadFn = bool (*)(std::uint64_t address, void* out, std::size_t n);

/// Where the jump at `address` goes (the forms hook libraries write); 0 when there is none.
inline std::uint64_t JumpTarget(ReadFn read, std::uint64_t address) {
  std::uint8_t b[12] = {};
  if (!read(address, b, 2)) return 0;
  if (b[0] == 0xEB) return address + 2 + static_cast<std::int8_t>(b[1]);
  std::int32_t rel = 0;
  std::uint64_t to = 0;
  if (b[0] == 0xE9) {
    if (!read(address + 1, &rel, 4)) return 0;
    return address + 5 + static_cast<std::int64_t>(rel);
  }
  if (b[0] == 0xFF && b[1] == 0x25) {
    if (!read(address + 2, &rel, 4) || !read(address + 6 + static_cast<std::int64_t>(rel), &to, 8)) return 0;
    return to;
  }
  if (b[0] == 0x48 && b[1] == 0xB8 && read(address, b, 12) && b[10] == 0xFF && b[11] == 0xE0) {
    std::memcpy(&to, b + 2, 8);
    return to;
  }
  return 0;
}

struct Lead {
  bool found = false;
  std::uint64_t relay = 0;   // the last jump before the module
  std::uint64_t target = 0;  // where in the module it goes
};

/// Follows the jumps from `site`; found when they lead into [begin, end).
inline Lead LeadsInto(ReadFn read, std::uint64_t site, std::uint64_t begin, std::uint64_t end) {
  std::uint64_t at = site;
  for (int hop = 0; hop < 4; ++hop) {
    const std::uint64_t to = JumpTarget(read, at);
    if (to == 0) return {};
    if (to >= begin && to < end) return {true, at, to};
    at = to;
  }
  return {};
}

/// MinHook keeps, in one 64-byte slot, the way on to the function as it was (whoever hooked it before included) and
/// right behind it the jump to the detour: `jmp [next]; address`. Pointing that jump at the start of its slot switches
/// the hook off and leaves every other hook as it is. Returns the slot, or 0 when `relay` isn't MinHook's.
inline std::uint64_t MinHookWayOn(ReadFn read, std::uint64_t relay, std::uint64_t begin, std::uint64_t end) {
  constexpr std::uint8_t kJmpNext[6] = {0xFF, 0x25, 0, 0, 0, 0};
  const std::uint64_t slot = relay & ~std::uint64_t{63};
  std::uint8_t b[28] = {};
  if (relay - slot < 14 || relay + 14 > slot + 64 || !read(relay - 14, b, sizeof(b))) return 0;
  if (std::memcmp(b, kJmpNext, 6) != 0 || std::memcmp(b + 14, kJmpNext, 6) != 0) return 0;
  std::uint64_t on = 0;
  std::memcpy(&on, b + 6, 8);
  return on == 0 || (on >= begin && on < end) ? 0 : slot;
}

/// Whether the call that returns to `back` went to a function hooked into [begin, end): then the plugin's function stands
/// in for one of the game's. Otherwise the game was handed the plugin's address (Echo's provider slots: a direct call to
/// a function of the game that jumps on to the provider's).
inline bool CalledAHooked(ReadFn read, std::uint64_t back, std::uint64_t begin, std::uint64_t end) {
  std::uint8_t op = 0;
  std::int32_t rel = 0;
  if (!read(back - 5, &op, 1) || op != 0xE8 || !read(back - 4, &rel, 4)) return false;
  return LeadsInto(read, back + static_cast<std::int64_t>(rel), begin, end).found;
}

}  // namespace evr::plugin_guard
