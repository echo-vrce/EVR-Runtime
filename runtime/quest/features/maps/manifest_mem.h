// The game's own table of every resource (CPackageManifest in memory), read and, for the Christmas lobby, changed.
// Static facts (libr15 md5 2b58d424..., read from AddPackage 0x02540904, FindEntry 0x025415c4, FindInfo 0x0254165c):
// manifest = *(*(libr15 + 0x376ed60) + 8); records of 32 bytes at [m+0], count [m+0x30], flags [m+0x38] (bit 0: not
// sorted yet); infos of 40 bytes at [m+0x40], count [m+0x70]; both searched by (type, name), signed, so an entry that is
// not in its place is not found, by the game or here.
#pragma once

#include <cstdint>
#include <vector>

#include "features/maps/lobby_swap.h"

namespace evr::quest::maps {

void SetLibR15(uint64_t bias);  // before anything else here

enum class Presence { kUnknown, kNo, kYes };
Presence InManifest(uint64_t type, uint64_t name);  // kUnknown: no manifest yet

// The plan's entries as they are now. False when one is missing or the table cannot be read.
bool ReadEntries(const Plan& p, std::vector<Entry>* out);
// Points every entry of the plan at `side`. Only when the whole table is on one side already; false = nothing written.
bool PointAt(const Plan& p, Side side, const char** why);

}  // namespace evr::quest::maps
