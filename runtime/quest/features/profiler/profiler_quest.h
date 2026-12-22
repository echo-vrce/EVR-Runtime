// The frame profiler on Quest: names the cause of every slow frame. README.md says what is measured, where the files
// are and what cannot be measured. Off unless <root>/evr-on-profiler exists: then nothing is hooked and no thread runs.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::profiler {

/// Before Install: where the player's eye is (three floats) and how many pieces are hidden there; -1: not known. Any thread.
void SetViewSource(int (*view)(float* eye));
/// Before Install: "name=free/size ..." of the game's memory pools, given its load bias. Our own thread asks.
void SetPoolSource(std::string (*pools)(std::uint64_t bias));
/// Once, after game/'s identity check: `libr15` is a dlopen handle, `bias` its load bias.
void Install(void* libr15, std::uint64_t bias, const std::string& root);

/// First thing in every RunLoop pass on the game thread, before the features' OnFrame calls.
void BeginPass(void* game);
/// After the last feature's OnFrame.
void EndFeatures();

}  // namespace evr::quest::profiler
