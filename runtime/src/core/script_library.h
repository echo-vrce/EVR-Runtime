// core/script_library.h: the game's script libraries (PC), which it loads and unloads as it likes, and code written into them.
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>

namespace evr {

/// The loaded base of script library `name` (lower case, a constant), or nullptr. Frame thread only; costs an atomic read.
HMODULE CachedLibrary(const char* name);

/// Writes `n` code bytes (VirtualProtect, copy, flush).
bool WriteCode(std::uint8_t* at, const std::uint8_t* bytes, std::size_t n);

}  // namespace evr
