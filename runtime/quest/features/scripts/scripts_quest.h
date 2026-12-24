// The game's scripts from outside the APK: the installed version's folder and the CDN packs in use, through the loader's
// EvrFind (crates/evr-loader-quest). The engine loads a script by its file name with dlopen (CSysModule::Load, libr15
// 0x2a9e16c); its import slot for dlopen is swapped (hook/import_hook.h), no instruction is patched. A script nobody has
// outside the APK, and every other library, loads as before. The copy keeps its file name: the engine finds a loaded
// module by it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace evr::quest::scripts {

/// "lib<16 hex digits>.so" out of a path, or "" (every other library).
std::string ScriptName(const char* path);

/// Swaps the slot of libr15.so. Call it as soon as libr15 is mapped. Logs one line.
bool HookGame();
/// Another libr15 than the known ones: the APK's own scripts from now on.
void Refuse();

/// `fn` hears of every script right after it was opened, before the game runs any of it (at most 4).
using LoadedFn = void (*)(const std::string& name, std::uint8_t* base, const char* path);
void OnLoaded(LoadedFn fn);
/// Where a script opened as `handle` is mapped, or null.
std::uint8_t* BaseOf(void* handle);

/// Tests only: the finder, and the replaced dlopen.
using FindFn = std::size_t (*)(const char* name, unsigned char* buf, std::size_t cap);
void SetFindForTests(FindFn f);
void* OpenForTests(const char* path, int flags);

}  // namespace evr::quest::scripts
