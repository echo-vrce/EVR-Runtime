// A second reader for the runtime's log lines (the profiler's mirror). evr::Log calls it with every finished line.
#pragma once

#include <atomic>

namespace evr::quest::log {
using TapFn = void (*)(const char* tag, const char* line);
inline std::atomic<TapFn> g_tap{nullptr};
}  // namespace evr::quest::log
