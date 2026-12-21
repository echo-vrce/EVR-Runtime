// The create/join feature's constants on Quest. It hooks no libr15 function. Each value MEASURED by lane U1 against
// the Quest release pack's mnu_master_lowspec tables (README section 1).
#pragma once

#include <cstdint>

#include "evr/symbol.h"

namespace evr::quest::createjoin {

// The PC level mnu_master (0xAC360E41E4EDE056) is not in the Quest pack; the menu level there is mnu_master_lowspec.
inline constexpr std::uint64_t kQuestLevel = evr::Symbol64("mnu_master_lowspec");
static_assert(kQuestLevel == 0xf927772b9e2aefb1ULL, "mnu_master_lowspec");

// The PC's card actors: each has one transform and one pointer mesh in the Quest level, and four actor-data hits.
inline constexpr std::uint64_t kPlayCard = 0xa3d3ef315cb999dbULL;    // PLAY: on Quest home pages 24, 26, 27
inline constexpr std::uint64_t kCreateCard = 0xff5375e5a4dee29dULL;  // CREATE GAME: Quest pose x -2.15
inline constexpr std::uint64_t kJoinCard = 0x097b785350a61c5fULL;    // JOIN VIA CODE: Quest pose x +2.15
// The stock third card (create_join_pc.cpp kTutorialsCard, 0.10.4): ONE transform in the real Quest table (lane U2,
// MEASURED with wiz.py: 1 occurrence of its id in mnu_master_lowspec.CTransformCR, 52,680 B).
inline constexpr std::uint64_t kTutorialsCard = 0xd763e348e835f249ULL;

}  // namespace evr::quest::createjoin
