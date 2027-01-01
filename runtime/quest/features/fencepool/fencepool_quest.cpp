#include "features/fencepool/fencepool_quest.h"

#include <vector>

#include "game/switches.h"
#include "hook/hook.h"
#include "log/log.h"

namespace evr::quest::fencepool {
namespace {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

// libr15 (build 4987566): how many fences are free, and the first of the 128 places.
constexpr u64 kCount = 0x379b1ac, kPlaces = 0x379c068 + 0x470;
constexpr unsigned kMost = 128;

// Every instruction that takes a fence out of its place (ldr xT, [xN, #0x470]) or puts one in (str).
struct Site {
    u64 at;
    unsigned t, n;
};
constexpr Site kTake[] = {{0x1888eb0, 0, 8},   {0x1888f28, 0, 8},   {0x1889d34, 21, 8}, {0x1889ec0, 28, 8},
                          {0x188a004, 28, 8}, {0x1891140, 21, 8}, {0x18ebe90, 11, 11}};
constexpr Site kPut[] = {{0x1882f70, 21, 8}, {0x1883d7c, 20, 8}, {0x1884e10, 19, 8},
                         {0x1889bac, 20, 8}, {0x18ebc7c, 20, 8}, {0x18f0d94, 19, 8}};

constexpr u32 Ldr(const Site& s) { return 0xf9423800u | s.n << 5 | s.t; }
constexpr u32 Str(const Site& s) { return 0xf9023800u | s.n << 5 | s.t; }

// x16 holds the place, x17 is spare; both are kept. No flags are touched.
std::vector<u32> TakeCode(const Site& s) {
    return {0xa9bf47f0u,                      // stp x16, x17, [sp, #-16]!
            0x9111c010u | s.n << 5,           // add x16, xN, #0x470
            0xc85ffe00u | s.t,                // again: ldaxr xT, [x16]
            0xb5000080u | s.t,                // cbnz xT, there
            0xd5033f5fu,                      // clrex
            0xd503203fu,                      // yield
            0x17fffffcu,                      // b again
            0xd503201fu,                      // there: nop
            0xc811fe1fu,                      // stlxr w17, xzr, [x16]
            0x35ffff31u,                      // cbnz w17, again
            0xa8c147f0u};                     // ldp x16, x17, [sp], #16
}
std::vector<u32> PutCode(const Site& s) {
    return {0xa9bf47f0u, 0x9111c010u | s.n << 5,
            0xc85ffe11u,                      // again: ldaxr x17, [x16]
            0xb4000091u,                      // cbz x17, free
            0xd5033f5fu, 0xd503203fu, 0x17fffffcu,
            0xd503201fu,                      // free: nop
            0xc811fe00u | s.t,                // stlxr w17, xT, [x16]
            0x35ffff31u, 0xa8c147f0u};
}

}  // namespace

std::string Change(u64 bias) {
    const auto word = [&](u64 at) { return *reinterpret_cast<const u32*>(bias + at); };
    for (const Site& s : kTake)
        if (word(s.at) != Ldr(s)) return "the game's code differs";
    for (const Site& s : kPut)
        if (word(s.at) != Str(s)) return "the game's code differs";
    // The takes first: a put waits for an empty place, and only the changed takes leave one. Stopping half way is safe.
    for (const Site& s : kTake)
        if (const auto r = hook::Replace(reinterpret_cast<void*>(bias + s.at), TakeCode(s)); !r.ok) return r.reason;
    for (const Site& s : kPut)
        if (const auto r = hook::Replace(reinterpret_cast<void*>(bias + s.at), PutCode(s)); !r.ok) return r.reason;
    return "";
}

void Install(u64 bias, const std::string& root) {
    if (!switches::Decide(root, "fencepool").stageB) return log::Log("fencepool: off (evr-off-fencepool or evr-look-fencepool)");
    if (*reinterpret_cast<const u32*>(bias + kCount) != 0) return log::Log("fencepool: off: the game has started Vulkan already");
    for (unsigned i = 0; i < kMost; ++i)
        if (reinterpret_cast<const u64*>(bias + kPlaces)[i] != 0) return log::Log("fencepool: off: the places are not empty");
    const std::string why = Change(bias);
    log::Log(why.empty() ? "fencepool: on: no two uploads get the same fence" : "fencepool: off: %s", why.c_str());
}

}  // namespace evr::quest::fencepool
