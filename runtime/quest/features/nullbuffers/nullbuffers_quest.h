// Gives every draw a buffer of zeros in the slots Echo leaves empty. CGStateCache::GetDescriptorSet skips an input that
// has no buffer, so the new set keeps whatever its memory held and the GPU reads from a wild address. README.md.
// It also keeps the draw sets Echo frees and hands them out again (set_store.h).
// On by default; off with <root>/evr-off-nullbuffers.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::nullbuffers {

/// Once, after game/'s identity check.
void Install(void* libr15, std::uint64_t bias, const std::string& root);
/// The start counts as good (game/: 600 passes): Vulkan runs and EchoCombat's own Vulkan hooks are in place.
void StartIsGood();

/// Tests: hooks the table now; "" when it is on, else why not. Filled(): sets given zeros so far. Reused(): how many of them were kept ones.
std::string HookNow(std::uint64_t bias);
std::uint64_t Filled();
std::uint64_t Reused();

}  // namespace evr::quest::nullbuffers
