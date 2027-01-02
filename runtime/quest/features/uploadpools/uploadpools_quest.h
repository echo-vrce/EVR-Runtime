// Each of Echo's 32 upload slots gets a Vulkan command pool of its own, so that two threads may write uploads at once. README.md.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::uploadpools {

/// Before the game starts Vulkan.
void Install(std::uint64_t bias, const std::string& root);

/// For its test: the change to the loops that wait ("" when all are in, else why not); what is done right after the game made its 32 command buffers, and right before it frees them.
std::string Untangle(std::uint64_t bias);
bool Split(std::uint64_t bias);
void Join(std::uint64_t bias);
void DropPools(std::uint64_t bias);

}  // namespace evr::quest::uploadpools
