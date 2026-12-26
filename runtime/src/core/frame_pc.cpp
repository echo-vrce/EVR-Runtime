// Per-frame callbacks (PC), from our own reading of echovr.exe (sha256 b6d08277...).
//
// CncaGame::RunMainLoop calls the clock (0x1400d00c0, microseconds) at the loop head 0x14050bd47; the loop's back
// edge (0x14050bf62) jumps there, so a clock call returning to 0x14050bd4c is exactly one frame. The clock is called
// from many threads, so the detour only compares its return address before passing through.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include "evr/core.h"
#include "evr/frame.h"

namespace evr {
namespace {

constexpr std::uint64_t kClockVA = 0x1400D00C0;
constexpr std::uint8_t kClockPrologue[] = {0x48, 0x83, 0xEC, 0x28, 0x83, 0x3D};
constexpr std::uint64_t kLoopHeadReturnVA = 0x14050BD4C;
// The call at the loop head: E8 + rel32 naming the clock, so a match proves the return address belongs to it.
constexpr std::uint64_t kLoopHeadCallVA = 0x14050BD47;
constexpr std::uint8_t kLoopHeadCall[] = {0xE8, 0x74, 0x43, 0xBC, 0xFF};

using ClockFn = std::uint64_t (*)();
ClockFn g_clock = nullptr;
std::uintptr_t g_loopReturn = 0;

std::mutex g_mutex;
std::vector<FrameFn> g_fns;
std::atomic<bool> g_logged{false};
thread_local bool t_inFrame = false;

// Frame-time stats, logged every kStatsSeconds: the main loop's frame times (loop head to loop head) and the share
// of each frame the runtime's own callbacks took, so a slow frame rate can be put on the game, the plugins or us.
constexpr double kStatsSeconds = 10.0;
constexpr std::size_t kStatsCap = 4096;
struct FrameStats {
  double freq = 0;           // QueryPerformanceFrequency, per ms
  LONGLONG last = 0;         // previous loop head
  LONGLONG windowStart = 0;
  float frameMs[kStatsCap];  // frame times this window (first kStatsCap)
  std::size_t n = 0;
  std::size_t total = 0;     // frames this window (also past the cap)
  double sumMs = 0, maxMs = 0, oursSumMs = 0, oursMaxMs = 0;
  std::size_t over11 = 0, over20 = 0, over50 = 0;
};
FrameStats g_stats;
// Each callback's own time this window, by its address (named in the log as an offset into evr-runtime.dll).
constexpr std::size_t kMaxFns = 64;
FrameFn g_fnAddr[kMaxFns];
double g_fnSumMs[kMaxFns];
double g_fnMaxMs[kMaxFns];
std::size_t g_fnCount = 0;

void NoteFn(FrameFn fn, double ms) {
  std::size_t i = 0;
  while (i < g_fnCount && g_fnAddr[i] != fn) ++i;
  if (i == g_fnCount) {
    if (g_fnCount == kMaxFns) return;
    g_fnAddr[g_fnCount] = fn;
    g_fnSumMs[g_fnCount] = g_fnMaxMs[g_fnCount] = 0;
    ++g_fnCount;
  }
  g_fnSumMs[i] += ms;
  g_fnMaxMs[i] = std::max(g_fnMaxMs[i], ms);
}

LONGLONG Now() {
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return t.QuadPart;
}

void LogStats(LONGLONG now) {
  FrameStats& s = g_stats;
  const double windowMs = static_cast<double>(now - s.windowStart) / s.freq;
  float p50 = 0, p99 = 0;
  if (s.n > 0) {
    std::sort(s.frameMs, s.frameMs + s.n);
    p50 = s.frameMs[s.n / 2];
    p99 = s.frameMs[std::min(s.n - 1, s.n * 99 / 100)];
  }
  const double avg = s.total ? s.sumMs / static_cast<double>(s.total) : 0;
  Log(LogLevel::Info,
      "[EVR.PERF] %.1f fps over %.1f s: frame avg %.2f ms p50 %.2f p99 %.2f max %.1f | over 11.1 ms %zu, over 20 ms "
      "%zu, over 50 ms %zu | runtime callbacks avg %.3f ms max %.2f ms",
      windowMs > 0 ? 1000.0 * static_cast<double>(s.total) / windowMs : 0, windowMs / 1000.0, avg, p50, p99, s.maxMs,
      s.over11, s.over20, s.over50, s.total ? s.oursSumMs / static_cast<double>(s.total) : 0, s.oursMaxMs);
  if (const SlowChecks c = TakeSlowChecks(); c.sumMs >= 1.0)
    Log(LogLevel::Info, "[EVR.PERF]   slow memory checks, all threads: %u, %.1f ms in all, max %.2f ms", c.count, c.sumMs, c.maxMs);
  // The costliest callbacks, offsets into evr-runtime.dll.
  HMODULE self = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCSTR>(&LogStats), &self);
  for (int k = 0; k < 4 && s.total; ++k) {
    std::size_t best = kMaxFns;
    for (std::size_t i = 0; i < g_fnCount; ++i)
      if (g_fnSumMs[i] >= 0 && (best == kMaxFns || g_fnSumMs[i] > g_fnSumMs[best])) best = i;
    if (best == kMaxFns || g_fnSumMs[best] <= 0) break;
    Log(LogLevel::Info, "[EVR.PERF]   callback evr-runtime.dll+0x%llx avg %.3f ms max %.2f ms",
        static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(g_fnAddr[best]) -
                                        reinterpret_cast<std::uintptr_t>(self)),
        g_fnSumMs[best] / static_cast<double>(s.total), g_fnMaxMs[best]);
    g_fnSumMs[best] = -1;
  }
  for (std::size_t i = 0; i < g_fnCount; ++i) g_fnSumMs[i] = g_fnMaxMs[i] = 0;
  s.n = s.total = 0;
  s.sumMs = s.maxMs = s.oursSumMs = s.oursMaxMs = 0;
  s.over11 = s.over20 = s.over50 = 0;
  s.windowStart = now;
}

void FrameStart(LONGLONG now) {
  FrameStats& s = g_stats;
  if (s.freq == 0) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    s.freq = static_cast<double>(f.QuadPart) / 1000.0;
    s.last = s.windowStart = now;
    return;
  }
  const double ms = static_cast<double>(now - s.last) / s.freq;
  s.last = now;
  if (s.n < kStatsCap) s.frameMs[s.n++] = static_cast<float>(ms);
  ++s.total;
  s.sumMs += ms;
  s.maxMs = std::max(s.maxMs, ms);
  s.over11 += ms > 11.1;
  s.over20 += ms > 20.0;
  s.over50 += ms > 50.0;
  if (static_cast<double>(now - s.windowStart) / s.freq >= kStatsSeconds * 1000.0) LogStats(now);
}

void RunFrame() {
  if (!g_logged.exchange(true)) Log(LogLevel::Info, "[EVR.FRAME] first frame on thread %lu", GetCurrentThreadId());
  const LONGLONG start = Now();
  FrameStart(start);
  std::vector<FrameFn> fns;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    fns = g_fns;
  }
  t_inFrame = true;
  for (FrameFn fn : fns) {
    const LONGLONG t0 = Now();
    fn();
    NoteFn(fn, static_cast<double>(Now() - t0) / g_stats.freq);
  }
  t_inFrame = false;
  const double ours = static_cast<double>(Now() - start) / g_stats.freq;
  g_stats.oursSumMs += ours;
  g_stats.oursMaxMs = std::max(g_stats.oursMaxMs, ours);
}

std::uint64_t ClockHook() {
  if (reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) == g_loopReturn) RunFrame();
  return g_clock();
}

}  // namespace

void OnFrame(FrameFn fn) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_fns.push_back(fn);
}

bool InFrame() { return t_inFrame; }

bool InstallFrameHook() {
  void* call = ResolveVA(kLoopHeadCallVA);
  if (call == nullptr || !CheckBytes(call, kLoopHeadCall, sizeof(kLoopHeadCall))) {
    Log(LogLevel::Warning, "[EVR.FRAME] loop head call mismatch: no frame callbacks");
    return false;
  }
  g_loopReturn = reinterpret_cast<std::uintptr_t>(ResolveVA(kLoopHeadReturnVA));
  return HookVA(kClockVA, kClockPrologue, reinterpret_cast<void*>(&ClockHook), reinterpret_cast<void**>(&g_clock),
                "Clock (frame)");
}

}  // namespace evr
