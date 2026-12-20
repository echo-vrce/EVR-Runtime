// The libr15 functions the social feature CALLS (it hooks nothing), in the Pin format of runtime/quest/game/pins.h.
// Used only by the game-held token source, which is OFF unless both `evr-on-social` and `evr-social-gametoken` exist.
//
// vaddr, size, mangled name: MEASURED from libr15.so's .dynsym (md5 2b58d424..., `nm -D -S`, lane Y1 syms.sh).
// The global's hash and the +0x30 string object: lane F1 (briefs FOUND-F1.md section 6, MEASURED there by objdump of
// CR15NetMatchmakerQueues Join 0x12b22b0-0x12b2334); the hash's name "CNSLoggedInUserAccessToken" READ by F1 from
// echo-symbols subsets/hash_lookup.json. The environment pointer's slot 0x3761210: F1 section 6 (CANDIDATE: read at
// run time only if the pointer it holds is readable). GetGlobal is hooked by game.cpp as an observer; calling it goes
// through that detour, which is harmless (it only counts).
#pragma once

#include <cstdint>

#include "game/pins.h"

namespace evr::quest::social::pins {

using evr::quest::game::Pin;

enum SocialPinId : int {
    kGetGlobal,  // CEnvironment::GetGlobal(this, CSymbol64, u64) const -> object* (x0), F1: candidate as a token source
    kGetString,  // CMemBlock::GetString() const -> const char* (8 bytes: a tail call or load; name only)
    kSocialPinCount
};

constexpr Pin kPins[kSocialPinCount] = {
    {"GetGlobal", "_ZNK10NRadEngine12CEnvironment9GetGlobalENS_9CSymbol64Ey", 0x00f92f2c, 264, 0xd10103ff},
    {"GetString", "_ZNK10NRadEngine9CMemBlock9GetStringEv", 0x011dc1d4, 8},
};

constexpr std::uint64_t kTokenGlobalSymbol = 0xdcbf969253dc35f8ULL;  // "CNSLoggedInUserAccessToken"
constexpr std::uint64_t kTokenObjectString = 0x30;                    // non-zero word here = a token is held
constexpr std::uint64_t kEnvironmentSlot = 0x03761210;                // libr15 vaddr of the CEnvironment* (candidate)

}  // namespace evr::quest::social::pins
