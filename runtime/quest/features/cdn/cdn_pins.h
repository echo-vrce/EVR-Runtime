// The libr15 functions the CDN feature observes, in the Pin format of game/pins.h (same identity: game/libr15_builds.h).
//
// Both are exported names in libr15.so's .dynsym (vaddr and size MEASURED by lane Q1 from the file
// port-scratch/S/libs/online-n1/libr15.so, md5 2b58d424..., with a .dynsym reader). Confidence:
// name + signature (the mangled name gives one reference argument each); the layouts of the argument structures are
// NOT known (README.md "The request structure" has what static reading shows, each INFERRED). Observers only.
#pragma once

#include <cstdint>

#include "game/pins.h"

namespace evr::quest::cdn {

// ONE owner per function entry (lane B7, runtime/quest/README.md "Hook owners"): AsyncResourceIOCallback belongs to
// the resources module, which chains Ducky's slot instead of patching the entry, so the asset client has NO hook
// there (its request observation is the resources module's `res io` lines). CGTextureResource::Attach is the asset
// client's: lane B6's TextureAttach observer (the name at +0x38) was moved into this one.
enum CdnPinId : int {
    kTextureAttach,
    kCdnPinCount
};

constexpr game::Pin kCdnPins[kCdnPinCount] = {
    // int CGTextureResource::Attach(SResourceAttachContext&): x0 = this (the texture resource), x1 = the context.
    // First words: sub sp,sp,#0xf0; stp x21,x20; stp x19,x30; ldr x8,[x0,#0x78]  (MEASURED, objdump)
    {"cdn.Attach", "_ZN10NRadEngine17CGTextureResource6AttachERNS_22SResourceAttachContextE", 0x018e75c4, 1032},
};

// The lobby terminals (cdn_terminal_quest.cpp). vaddr and size from the same file's .dynsym; argument registers read from
// the code: MatchmakingStatus x1 = its 8 flag bytes; SetText x0 = the canvas system, w1 = the canvas handle, x2 = the
// item, x3 = the text (its import slot is swapped, the function belongs to features/wording); SendComponentEvent
// (game/pins.h owns the hook) is only called.
enum TerminalPinId : int { kTerminalStatus, kTerminalText, kTerminalSend, kTerminalPinCount };

constexpr game::Pin kTerminalPins[kTerminalPinCount] = {
    {"cdn.MatchmakingStatus",
     "_ZNK10NRadEngine8NRadGame34CR15NetMatchmakingStatusExpressionclERNS1_7SOutputERNS_13SScriptThreadE", 0x0232a0cc, 128},
    {"cdn.SetText", "_ZN10NRadEngine11CCanvasUICS7SetTextENS_18SCompactPoolHandleENS_9CSymbol64EPKc", 0x0139111c, 0},
    {"cdn.SendComponentEvent", "_ZN10NRadEngine13CncaGameSpace18SendComponentEventERKNS_15SComponentEventEj", 0x01807264, 0},
};

}  // namespace evr::quest::cdn
