// Keeps the shader pipelines Echo compiled for the next start. Echo looks for its own cache file at every start and never
// writes one (CGRawInterfaceVK::SavePipelineCache has no caller), so each first visit compiles again. README.md.
// On by default; off with <root>/evr-off-pipelines.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::pipelines {

/// Once, after game/'s identity check and before Echo starts Vulkan.
void Install(void* libr15, std::uint64_t bias, const std::string& root);
/// The start counts as good (game/: 600 passes): a file that was read did no harm.
void StartIsGood();

/// Once per frame, on the game-loop thread: says that the game runs.
void OnFrame();

/// Tests: writes `size` bytes of cache data as the game's file.
bool SaveTo(const std::string& path, const std::string& file);

}  // namespace evr::quest::pipelines
