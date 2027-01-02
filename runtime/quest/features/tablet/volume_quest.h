// VOLUME - and VOLUME + on the tablet's page of another player (runtime/src/tablet/volume_panel.h) for the Quest.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::tablet {
/// `voices`: the voice hooks are in (features/voice). One log line, whether it is on or why not.
bool InstallVolume(void* libr15, std::uint64_t bias, const std::string& root, bool voices);
}  // namespace evr::quest::tablet
