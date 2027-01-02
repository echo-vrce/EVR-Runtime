// The hooks of runtime/src/voice/receiver.h in libr15.
#pragma once

#include <cstdint>

namespace evr::quest::voice {
/// All four functions or none. False: the game's code differs, or a hook failed.
bool Install(void* libr15, std::uint64_t bias);
}  // namespace evr::quest::voice
