// A stand-in for the loader (hid.dll) with the update exports updates_pc.cpp asks for: always one offer, whose version
// changes with every read, so every text made from it is a new string.
#include <atomic>
#include <cstddef>
#include <cstdio>

namespace {
std::atomic<int> g_reads{0}, g_skips{0}, g_starts{0};
}

extern "C" {
__declspec(dllexport) std::size_t EvrUpdateStatus(char* buffer, std::size_t capacity) {
  const int n = std::snprintf(buffer, capacity,
                              R"({"state":"offer","version":"9.%d","title":"","notes":["a note long enough to be on the heap"]})",
                              ++g_reads);
  return static_cast<std::size_t>(n);
}
__declspec(dllexport) int EvrUpdateStart() { return ++g_starts, 0; }
__declspec(dllexport) int EvrUpdateSkip() { return ++g_skips, 0; }
__declspec(dllexport) int EvrUpdateRelaunch() { return 0; }
__declspec(dllexport) int EvrUpdateBootOk() { return 0; }
__declspec(dllexport) int FakeSkips() { return g_skips; }
__declspec(dllexport) int FakeStarts() { return g_starts; }
}
