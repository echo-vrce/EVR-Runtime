// The early-quit lockout's Quest logic that touches game memory through plain pointers, kept apart from the hooks
// (earlyquit_quest.cpp) so it is tested on a fake CR15NetGame. The decisions themselves are the PC's, unchanged:
// runtime/src/earlyquit/lockout_rules.h.
#pragma once

#include <cstddef>
#include <cstdint>

#include "earlyquit/lockout_rules.h"

namespace evr::quest::earlyquit {

using namespace ::evr_earlyquit;  // the PC's rules and constants (Lockout, WarningStep, kWarningBit, ...)

// CR15NetGame fields on Quest (MEASURED, objdump of the setter 0x126ad54 and the expression 0x2321ba0): the same
// offsets as the PC's lockout_pc.cpp.
namespace field {
constexpr std::size_t kHeldStamp = 0x64820;  // setter: ldr x14,[this+0x64820]; stp x1,x14(-1),[..]
constexpr std::size_t kExpiry = 0x64828;     // setter writes -1; expression reads it
constexpr std::size_t kEarlyQuits = 0x64830; // setter: stp w3,w4,[x11,#0x10]
constexpr std::size_t kFlagsPtr = 0x2da0;    // -> u64 flags (setter, SetEarlyQuitWarningShown, expression)
constexpr std::size_t kFlagsByte = 0x64847;  // flags callback: strb w8,[x0,#0x64847]
constexpr std::size_t kOutActive = 0x00;     // expression: strb wzr,[x1]   (hard-coded false)
constexpr std::size_t kOutSeconds = 0x10;    // expression: stp x22(expiry),x8(seconds left),[x1,#8]
constexpr std::uint64_t kRunningBit = 1ULL << 45;
}  // namespace field

struct Before {
    std::int64_t held = -1;
    std::int32_t quitsBefore = 0;
};
Before ReadBefore(const std::uint8_t* netGame);

/// What the hook does after the stock setter ran (PC SetterHook, lockout_pc.cpp:305-341).
struct Outcome {
    Lockout lockout;        // take / expiry / running
    bool newQuit = false;   // Atlas counted a new early quit (not the login count)
    bool noticeDue = false; // the PC's tablet notice would be pending (not ported: README)
};
Outcome Decide(const Before& b, std::int64_t stamp, std::int64_t expiry, std::int32_t earlyQuits, std::int64_t now);

/// The writes for an Outcome the game took: expiry back in place, bit 45 follows it, bit 46 on a new quit.
/// `flags` may be null (then only the expiry is written). Returns false when nothing was written (not taken).
bool ApplyOutcome(std::uint8_t* netGame, std::uint64_t* flags, const Outcome& o);

/// The expression's "countdown active" from its "seconds left" (PC ExpressionHook). Returns the new value.
bool FixExpressionOutput(std::uint8_t* out);

/// The menu page's bit 46 against Atlas's report (PC ApplyWarning). Mutates both; returns the step taken.
WarningStep StepWarning(std::uint64_t& flagsWord, bool& atlasReported);

/// A code word before a patch: the stock word, already ours, or something else (then it is left alone).
enum class WordState { kStock, kOurs, kDiffers };
WordState ClassifyWord(std::uint32_t current, std::uint32_t stock, std::uint32_t ours);

/// One aligned 32-bit store into code: mprotect RWX around it, or /proc/self/mem when mprotect is refused; then the
/// instruction cache is cleaned. False when `at` is not 4-aligned or both ways fail. Sets *viaProcMem when given.
bool WriteCodeWord(void* at, std::uint32_t value, bool* viaProcMem = nullptr);

}  // namespace evr::quest::earlyquit
