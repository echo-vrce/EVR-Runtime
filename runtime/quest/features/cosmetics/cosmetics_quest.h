// The cosmetics feature on Quest (port of runtime/src/cosmetics/cosmetics_pc.cpp): Story rarity in the item frames
// and the booth's rarity label and source line.
//
// Stage A (default ON; off with the file <root>/evr-off-cosmetics): pass-through observers on every function of the
//   table (cosmetics_pins.h): first 10 calls each with their argument registers, then a count every 5000th call.
// Stage B (default OFF; on with the file <root>/evr-on-cosmetics): the PC behaviour through those pins. It acts only
//   through pins of confidence "name + signature" that resolved; a lower pin stays observer-only and says so.
// A file <root>/evr-nohook-<label> skips that one hook, as in game.cpp.
#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace evr::quest::cosmetics {

// `libr15` = dlopen("libr15.so", RTLD_NOLOAD) handle, `bias` = its load bias (module::Module::bias), `root` = the
// loader's folder. Call after game.cpp has checked libr15's identity. Returns the number of hooks installed.
int Install(void* libr15, std::uint64_t bias, const std::string& root);

// The source line (under the name in the booth) of CDN items, by internal name symbol. Replaces the last set.
void SetSourceLines(std::map<std::uint64_t, std::string> lines);

}  // namespace evr::quest::cosmetics
