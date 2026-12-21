// The resources feature on Quest: serve replacement resource buffers to the game (port of
// runtime/src/core/resources_pc.cpp). Other features register through the PC API, unchanged (evr/resources.h:
// RegisterResourceTransform, RegisterResourceOverride); this header adds the Quest install.
//
// Levels, chosen by files in the loader's folder (root):
//   0 (default): every check runs and is logged; nothing is written to the slot.
//   1 evr-observe-resources: the slot is chained; the handler calls the previous function, then only logs
//     FOUND-F2's observations for the first 20 calls (pointers and hashes only).
//   2 evr-on-resources: replacement active (and the same observation lines).
//   evr-off-resources: nothing at all (no checks, no log beyond one line).
// Levels 1 and 2 are undone by evr::quest::resources::Remove() (one compare-and-swap store of the previous value).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "features/resources/resources_core.h"

namespace evr::quest::resources {

// `libr15` = dlopen("libr15.so", RTLD_NOLOAD) handle, `bias` = its load bias (module::Module::bias), `root` = the
// loader's folder, `libr15_md5` = the md5 game.cpp measured (module::Identity::md5). Call after game.cpp's identity
// check has passed. Returns the level in force, or -1 when refused or off (the reason is logged).
int Install(void* libr15, uint64_t bias, const std::string& root, const std::string& libr15_md5);

// Level 2's file-driven part (lane B7's code, split out by lane B8 so the container test reaches it): the test
// switches evr-test-res-same / evr-test-res-alloc and the local files res-<type>-<name>.bin in `root`. Returns the
// watch list (common_white, evr_lobby_poster, every local file's name). Called by Install at level 2 only.
std::vector<uint64_t> ConfigureServeLevel(const std::string& root);

}  // namespace evr::quest::resources
