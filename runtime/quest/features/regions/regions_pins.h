// The regions feature's constants and libr15 pins on Quest (lane U2, 2026-12-20; table key fixed and the GUILD row's
// pins added by lane U3, from lane F4's static read port-scratch/F4/guild-row-finds.md).
#pragma once

#include <cstdint>

#include "game/pins.h"
#include "menu/guild_row.h"

namespace evr::quest::regions {

using Pin = evr::quest::game::Pin;

// The CREATE GAME wizard's language table: asset id guild_row.h kWizardTable (0xbc825c6476dc43b9), the same id on
// Quest. The registry (features/resources) matches buffer 0 on the CLASS symbol the game stores at res+0x28
// (resources_core.cpp:180-181, resources_pins.h:56), not on a manifest row's type:
//  - MEASURED in the game by lanes B7 and B9 (`res watch`): textures are requested as 0xb3ebe9e0bf0eb81f, which
//    echo-symbols names "CGTextureResource" (the bare class), not "CGTextureResourceAndroid" (the manifest's form);
//  - MEASURED by lane F4 (disassembly of CncaGame::LocalizedText 0x017fac90): the game itself asks the resource
//    manager for this table with type 0x1f081c92d7eea2e1 = Symbol64("CLanguageTableResource") (echo-symbols names it).
// So the key is 0x1f081c92d7eea2e1. NOT 0x321319f39ee54ff6 (U2's value: the wizard's option definitions, 2338 B,
// first word 0) and NOT 0x073874ec44073724 ("CLanguageTableResourceAndroid", the manifest row of the real 795-byte
// table in package 2b47aab238f60515_0). The headset confirms it with `regions: wizard table accepted (bytes=795`.
inline constexpr std::uint64_t kTableType = 0x1f081c92d7eea2e1ULL;
inline constexpr std::uint64_t kWizardTable = evr_guild_row::kWizardTable;
static_assert(kWizardTable == 0xbc825c6476dc43b9ULL, "wizard table asset id");

// How often the worker asks Atlas (regions_pc.cpp Worker: 30 s after an answer, 5 s after none).
inline constexpr int kRefreshSeconds = 30;
inline constexpr int kRetrySeconds = 5;

// The GUILD row's functions (F4 pins-f4.tsv: names and sizes from .dynsym, first words from the file, registers from
// each entry's disassembly). Resolved as game/pins.h's: dlsym(mangled) must equal load bias + vaddr, first word equal.
enum RowPinId : int {
    kLocLookup,      // HOOKED (owner: regions; no other feature hooks it)
    kCanvasSetText,  // CALLED only
    kCanvasName,     // CALLED only
    kRowPinCount
};
inline constexpr Pin kRowPins[kRowPinCount] = {
    // CncaGame::LocalizedText(CSymbol64, CSymbol64) const: x0 CncaGame* (unused), x1 table asset, x2 string id -> x0
    // const char* or null. PC 0x1404FF900 (mgr, table, id). Confidence: name + signature.
    {"LocLookup", "_ZNK10NRadEngine8CncaGame13LocalizedTextENS_9CSymbol64ES1_", 0x017fac90, 196, 0xd10083ff},
    // CUICanvasInstance::SetText(SUIPrimitiveID, const char*): x0 canvas, w1 element, x2 text -> w0 1/0; copies the
    // text. PC 0x140727F10. NOT wording's hook (that is CCanvasUICS::SetText 0x0139111c). Confidence: name + signature.
    {"CanvasSetText", "_ZN10NRadEngine17CUICanvasInstance7SetTextENS_14SUIPrimitiveIDEPKc", 0x01a65c5c, 220, 0xd100c3ff},
    // CUICanvasInstance::CanvasName() const: x0 canvas -> x0 CSymbol64 (ldr x8,[x0,#8]; ldr x8,[x8,#0x70]; ldr x0,[x8]).
    // Quest form of PC CanvasAsset (res+0x38). That it equals kRowCanvas / kPickerCanvas: candidate (headset logs it).
    {"CanvasName", "_ZNK10NRadEngine17CUICanvasInstance10CanvasNameEv", 0x01a65ae0, 16, 0xf9400408},
};
// CUICanvasInstance::Enable(SUIPrimitiveID, unsigned) 0x01a66b2c (PC element visible 0x14071C820, shape-matched) is
// HOOKED BY features/cosmetics (cosmetics_pins.h "Enable", stage A observer): regions does not hook it again but takes
// a callback from cosmetics' DEnable (README section 3, the integrator's line): regions::FilterEnable.
inline constexpr std::uint64_t kEnableVaddr = 0x01a66b2c;

}  // namespace evr::quest::regions
