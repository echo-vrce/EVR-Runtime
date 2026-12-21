// A copy of EchoConstruct loader/plugin/evr_host.h: keep the two the same.
// The C ABI between EVR-Runtime and EvrMapLoader.dll (the map loader built without nevr). EVR-Runtime loads the
// DLL from its own release folder at boot, before it installs any hook of its own, and calls EvrMapLoaderStart
// once. A copy of this header lives in EVR-Runtime (runtime/src/maps/evr_map_loader_abi.h); bump kEvrMapLoaderAbi
// on any change to the struct.
#pragma once

#include <cstdint>

extern "C" {

#define EVR_MAP_LOADER_ABI 2u

typedef void (*EvrMapLoaderLogFn)(int level, const char* line);  // level: 1 info, 2 warning
// Asked on the engine thread each time a stock level that an installed map replaces is about to load: 1 loads the
// map, 0 the stock level. May take a moment (the game is about to show its loading screen). Must not throw.
typedef int (*EvrMapLoaderAllowFn)(std::uint64_t level);

struct EvrMapLoaderHost {
    std::uint32_t     size;        // sizeof(EvrMapLoaderHost)
    std::uint32_t     abi;         // EVR_MAP_LOADER_ABI
    std::uintptr_t    image_base;  // echovr.exe's base
    const wchar_t*    root;        // the loader root: holds maps\ and cache\ (no trailing slash)
    int               testmap;     // 1: index only maps\.testmap
    EvrMapLoaderLogFn log;         // may be null
    EvrMapLoaderAllowFn allow;     // may be null: every installed map loads
};

// 1: the maps are indexed and the hooks armed. 0: nothing was patched and the game runs stock (the log says why).
typedef int (*EvrMapLoaderStartFn)(const EvrMapLoaderHost* host);
// The loader's release version, e.g. "0.1.18".
typedef const char* (*EvrMapLoaderVersionFn)();
}
