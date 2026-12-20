// The regions feature's platform-free logic, ported from runtime/src/menu/regions_pc.cpp (0.10.4): its AskAtlas reply
// reading, the label -> code map and the table edit (the PC's Worker, minus the heap scan and the game-loop write).
// The table rules themselves are runtime/src/menu/region_labels.h and the guild list guild_row.h, used UNCHANGED.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "menu/guild_row.h"
#include "menu/region_labels.h"

namespace evr::quest::regions {

/// "GB London" -> "gblondon" (regions_pc.cpp Squash).
std::string Squash(const std::string& s);

/// Atlas's regions with servers, best ping first (ties keep Atlas's order), then AUTO (regions_pc.cpp AskAtlas).
struct Live {
    std::vector<std::string> labels;
    std::map<std::string, std::string> codes;  // squashed label -> region code; AUTO -> "default"
};
/// Reads an invite/regions reply; false (and `live` untouched) when it is not a JSON array.
bool ReadRegions(const std::string& body, Live* live);

/// invite/regions' request body: {"experience":"social"} plus "group_id" for a picked guild.
std::string RegionsRequest(const std::string& guild);

/// The changed table for `live` (regions_pc.cpp Worker: Parse, StockSlots, Apply on a copy). Returns false and
/// leaves `out` empty when the bytes are not the stock wizard table or nothing could be written. `codes` gets the
/// written (possibly cut) labels' codes, as the PC keeps them for CodeForLabel.
bool EditTable(const std::uint8_t* table, std::size_t size, const Live& live, std::vector<std::uint8_t>* out,
               std::vector<std::string>* written, std::map<std::string, std::string>* codes);

}  // namespace evr::quest::regions
