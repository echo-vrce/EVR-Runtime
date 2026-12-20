// The libr15 functions the CDN feature observes, in the Pin format of game/pins.h (same identity: kLibr15Md5).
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

}  // namespace evr::quest::cdn
