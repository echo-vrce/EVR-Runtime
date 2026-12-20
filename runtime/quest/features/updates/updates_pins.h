// The UPDATES feature's pins: it hooks no libr15 function (the PC file has no game address of its own either), so
// this header holds the constants that differ on Quest. Each value MEASURED by lane U1 (README section 1).
#pragma once

#include <cstdint>

#include "evr/symbol.h"

namespace evr::quest::updates {

// The Quest menu level. The PC registers its edits for mnu_master (0xAC360E41E4EDE056); the Quest release pack holds
// no resource of that name: its 56 menu-level rows are all named mnu_master_lowspec (0xf927772b9e2aefb1).
inline constexpr std::uint64_t kQuestLevel = evr::Symbol64("mnu_master_lowspec");
static_assert(kQuestLevel == 0xf927772b9e2aefb1ULL, "mnu_master_lowspec");

// The loader that carries the EvrUpdate* exports on Quest (crates/evr-loader-quest).
inline constexpr const char* kLoaderSoname = "libevr_loader.so";

}  // namespace evr::quest::updates
