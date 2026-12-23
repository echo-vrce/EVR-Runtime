// Where a text was set: SetText's own arguments (a canvas system and a pool handle) with what they led to, so that a later
// write can tell whether the canvas is still the same one. READ from CCanvasUICS::SetText (libr15+0x139111c).
#pragma once

#include <cstdint>

#include "crash/guard.h"

namespace evr::quest::uitext {

struct CanvasPlace {
    std::uint64_t system = 0, handle = 0;         // SetText's first two arguments
    std::uint64_t vtable = 0, space = 0, canvas = 0;  // what they led to
    bool operator<(const CanvasPlace& o) const { return system != o.system ? system < o.system : handle < o.handle; }
};

/// Follows a canvas system and a pool handle, as SetText does.
inline bool LookAt(std::uint64_t system, std::uint64_t handle, CanvasPlace* out) {
    std::uint64_t slots = 0, pool = 0;
    std::uint16_t dense = 0;
    *out = {system, handle, 0, 0, 0};
    return guard::TryRead(system, &out->vtable, 8) && guard::TryRead(system + 0x80, &out->space, 8) &&
           guard::TryRead(system + 0xc8, &slots, 8) && guard::TryRead(slots + 4 * (handle & 0xffff), &dense, 2) &&
           guard::TryRead(system + 0xf8, &pool, 8) && guard::TryRead(pool + 0xb8ull * dense + 0xb0, &out->canvas, 8) &&
           out->space != 0 && out->canvas != 0;
}
inline bool StillThere(const CanvasPlace& p) {
    CanvasPlace now;
    return LookAt(p.system, p.handle, &now) && now.vtable == p.vtable && now.space == p.space && now.canvas == p.canvas;
}

}  // namespace evr::quest::uitext
