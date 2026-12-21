// The GUILD row's hint line (PC regions_pc.cpp HintFilter, registered there with evr::OnUiTextSet). On Quest it rides
// features/wording's existing SetText detour as one more filter (README section 3), so it is kept free of every other
// dependency: wording's own test links only this file of the regions folder.
#pragma once

#include <cstdint>

namespace evr::quest::regions {

/// Non-null: hand SetText this text instead (the row's hint while the GUILD row is shown in stage B), else null.
const char* FilterText(std::uint64_t item, const char* text);

/// Set by the GUILD row: true while it is the GUILD row and stage B is armed.
void SetHintActive(bool on);

/// The stock and the GUILD hint (guild_row.h kStockHint / kHint; static_assert'ed equal in guild_row_logic.cpp).
inline constexpr char kStockHintText[] = "Choose ai difficulty";
inline constexpr char kGuildHintText[] = "Choose the guild that hosts the game";

}  // namespace evr::quest::regions
