// The package side on Quest (port of runtime/src/core/packages_pc.cpp), as far as FOUND-F2 sec. 5's facts carry:
// OBSERVER by default. The PC API of evr/packages.h is kept (OnStockPackagesAdded, OnBeforeStockPackages,
// AddPackage) so features port onto it unchanged, but registered callbacks run, and AddPackage calls the game, only
// with the file evr-on-packages, and AddPackage refuses a non-null root.
//
// Open points (README "Package side"):
//   - what root = 0 means (stock passes 0; "default root" is INFERRED) and what a non-null root would do (untested);
//   - AddPackage's return value (0 = ok as on PC: INFERRED, CPackageManifest::AddPackage not read);
//   - the Quest name of the platform folder the sets live in (NOT FOUND);
//   - from which thread a late AddPackage is safe (the game itself mounts one late from a net component: INFERRED).
//
// There is no hook here: game.cpp already owns the one inline hook on AddPackage (pins.h kAddPackage). Its detour
// calls Before() and After() around the original (integrator lines in README.md).
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::resources::packages {

struct PkgTarget {
    uint64_t libr15_bias = 0;
    void* const* manager_global = nullptr;  // libr15+0x376ed60: CResourceManager* once InitGlobals made it
    uint64_t last_stock_ret = 0;            // absolute return address of the last stock AddPackage
    void* add_package = nullptr;            // CResourceManager::AddPackage (absolute)
    bool active = false;                    // evr-on-packages present
};

// In the game: resolve from libr15 (AddPackage by dlsym == bias + vaddr) and read evr-on-packages. False (logged)
// when AddPackage does not resolve.
bool Init(void* libr15, uint64_t bias, const std::string& root);
void InitForTarget(const PkgTarget& t);  // tests

// From game.cpp's AddPackage detour: Before() ahead of the original, After() with its result and the detour's
// own return address (__builtin_return_address(0)).
void Before(void* manager, uint64_t set, const char* root);
void After(void* manager, uint64_t set, const char* root, uint64_t return_address, uint32_t result);

void ResetForTest();

}  // namespace evr::quest::resources::packages
