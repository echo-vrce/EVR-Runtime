// The early-quit lockout's libr15 functions and fields, in the Pin format of game/pins.h.
//
// Every number below is MEASURED on port-scratch/S/libs/online-n1/libr15.so (md5 2b58d424...):
// names, vaddrs and sizes by `nm -D -S` (all three functions are exported, so their confidence is "name + signature"),
// first words, field offsets and the patch word by `objdump -d` over each function's range (README, table).
#pragma once

#include <cstddef>
#include <cstdint>

#include "game/pins.h"

namespace evr::quest::earlyquit::pins {

using evr::quest::game::Pin;

enum Id : int { kSetter, kExpression, kFlagsCallback, kPinCount };

constexpr Pin kPins[kPinCount] = {
    // CR15NetGame::SetEarlyQuitPenaltyLevel(long stamp, long expiry, u32 quits, u32 steady, u32 steadyQuits, u8 level,
    // u8 steadyLevel): x0 this, x1 stamp, x2 expiry (never read by the stock body), w3..w5, w6, w7.
    // First word: mov w8,#0x4820 (then movk #6,lsl#16: the field 0x64820).
    {"EqSetter", "_ZN10NRadEngine8NRadGame11CR15NetGame24SetEarlyQuitPenaltyLevelElljjjhh", 0x0126ad54, 204,
     0x52890408},
    // CR15NetEarlyQuitPenaltyExpression::operator()(SOutput&, SScriptThread&) const: x0 this, x1 out, x2 thread.
    // First word: stp x27,x26,[sp,#-0x50]!
    {"EqExpression",
     "_ZNK10NRadEngine8NRadGame33CR15NetEarlyQuitPenaltyExpressionclERNS1_7SOutputERNS_13SScriptThreadE", 0x02321ba0,
     384, 0xa9bb6bfb},
    // CR15NetGame::EarlyQuitFeatureFlagsCB(STcpMsg<SNSEarlyQuitFeatureFlags> const&): x0 this, x1 msg. First word:
    // ldr x8,[x1,#8] (the message's payload pointer; its first byte is the flags Atlas sent).
    {"EqFlagsCB",
     "_ZN10NRadEngine8NRadGame11CR15NetGame23EarlyQuitFeatureFlagsCBERKNS_7STcpMsgINS_24SNSEarlyQuitFeatureFlagsEEE",
     0x0126ac24, 44, 0xf9400428},
};

// The flags callback's mask: `and w8,w8,#0xdddddddd` at +0x18 (0x126ac3c). Ours: `and w8,w8,#0xff`, the word the
// setter itself uses at 0x126add0 (so the encoding is one the compiler emitted for this very binary).
constexpr std::size_t kFlagsMaskAt = 0x18;
constexpr uint32_t kFlagsMaskStock = 0x1202e908;
constexpr uint32_t kFlagsMaskOurs = 0x12001d08;

// The dispatcher the stock setter tail-calls (through PLT 0xf21530): CR15NetGame::SendComponentEventGlobal(CSymbol64),
// x0 netGame, x1 hash. Hooked by game/ as an observer (kNetEventGlobal); this feature only CALLS it.
constexpr const char* kDispatchMangled = "_ZN10NRadEngine8NRadGame11CR15NetGame24SendComponentEventGlobalENS_9CSymbol64E";
constexpr uint64_t kDispatchVaddr = 0x01244758;
// The penalty event's hash, an 8-byte literal the setter loads with adrp+add #0x564, `and ~7`.
constexpr uint64_t kPenaltyEventVaddr = 0x02ba7560;
constexpr uint64_t kPenaltyEvent = 0xA2E48B35C7CD078FULL;

// Check only: CR15NetGame::SetEarlyQuitWarningShown() clears bit 46 of [[x0+0x2da0]] then raises the same event.
constexpr const char* kWarningShownMangled = "_ZN10NRadEngine8NRadGame11CR15NetGame24SetEarlyQuitWarningShownEv";
constexpr uint64_t kWarningShownVaddr = 0x01292760;
constexpr uint32_t kWarningShownFirst = 0xf956d008;  // ldr x8,[x0,#0x2da0]

}  // namespace evr::quest::earlyquit::pins
