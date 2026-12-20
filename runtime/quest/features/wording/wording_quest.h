// The wording feature on Quest: a port of runtime/src/menu/wording_pc.cpp's text filter onto libr15's own UI text
// function, CCanvasUICS::SetText(SCompactPoolHandle, CSymbol64 item, const char* text) at libr15+0x0139111c.
//
// Stage A (default ON; off with the file <root>/evr-off-wording): a pass-through observer. Every SetText call is
//   checked against the PC table; a text the table would replace is logged as `wording: match "<stock>" ...` (first
//   20), and every 5000th call a count. Other texts are never logged (they can carry account names): length only.
// Stage B (default OFF; on with the file <root>/evr-on-wording): the replacement, logged as
//   `wording: "<old>" -> "<new>"` (first 20). Display-only: nothing the game sends changes.
// A file <root>/evr-nohook-SetText skips the hook, as in game.cpp.
//
// Not ported: the PC half that rewrites stock strings inside the script libraries for texts that skip the setter
// (wording_pc.cpp Scan/WatchLoads; on Quest the script libraries are lib<16 hex>.so files).
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::wording {

// `libr15` = dlopen("libr15.so", RTLD_NOLOAD) handle, `bias` = its load bias, `root` = the loader's folder. Call after
// game.cpp has checked libr15's identity. Returns 1 when the hook is in, else 0.
int Install(void* libr15, std::uint64_t bias, const std::string& root);

}  // namespace evr::quest::wording
