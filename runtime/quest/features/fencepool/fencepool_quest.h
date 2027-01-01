// Two uploads never get the same Vulkan fence: Echo's stack of free fences is made safe for several threads. README.md.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::fencepool {

/// Before the game starts Vulkan: the stack must still be empty.
void Install(std::uint64_t bias, const std::string& root);

/// For its test: only the changes to the code. "" when all are in, else why not.
std::string Change(std::uint64_t bias);

}  // namespace evr::quest::fencepool
