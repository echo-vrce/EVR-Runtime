#include "features/arena/arena_quest.h"

#include <time.h>

#include <algorithm>
#include <atomic>
#include <cstring>

#include "features/arena/in_arena.h"
#include "features/profiler/place.h"
#include "game/switches.h"
#include "log/log.h"

namespace evr::quest::arena {
namespace {

using u64 = std::uint64_t;
// XR_EXT_performance_settings
using LevelFn = std::int32_t (*)(u64 session, int domain, int level);
constexpr int kCpu = 1, kGpu = 2, kSustainedHigh = 50, kBoost = 75;
constexpr u64 kLookMs = 500;
constexpr u64 kAgainMs = 15000;  // the headset ends a CPU boost by itself; EchoCombat's library asks again this often

std::atomic<bool> g_on{false};
std::atomic<LevelFn> g_level{nullptr};
std::atomic<u64> g_session{0};
std::atomic<int> g_asked[3] = {kSustainedHigh, kSustainedHigh, kSustainedHigh};  // by domain: what the library wants

std::int32_t DLevel(u64 session, int domain, int level) {
    if (domain == kCpu || domain == kGpu) {
        g_asked[domain].store(level);
        if (Here()) level = std::max(level, kBoost);
    }
    return g_level.load()(session, domain, level);
}

std::int32_t Ask(int domain, int level) {
    const LevelFn f = g_level.load();
    const u64 session = g_session.load();
    return f == nullptr || session == 0 ? -1 : f(session, domain, level);
}

}  // namespace

void Prepare(const std::string& root) {
    g_on.store(switches::Decide(root, "speed").stageB);
    log::Log("arena: CPU and GPU boost %s", g_on.load() ? "on" : "off (evr-off-speed)");
}

bool WantsOpenXr() { return g_on.load(); }

void SeeFunction(const char* name, void** function) {
    if (!g_on.load() || std::strcmp(name, "xrPerfSettingsSetPerformanceLevelEXT") != 0 || *function == reinterpret_cast<void*>(&DLevel)) return;
    g_level.store(reinterpret_cast<LevelFn>(*function));
    *function = reinterpret_cast<void*>(&DLevel);
}

void SetSession(u64 session) { g_session.store(session); }

void Tick(bool arena, u64 nowMs) {
    static u64 last = 0;  // the game thread's
    const bool was = g_inArena.exchange(arena);
    if (arena != was) log::Log("arena: %s", arena ? "in: drawn as stock Echo does" : "left");
    if (!g_on.load()) return;
    if (arena && !was) {
        const int cpu = Ask(kCpu, kBoost), gpu = Ask(kGpu, kBoost);
        log::Log("arena: CPU and GPU boost asked for (%d, %d)", cpu, gpu);
        last = nowMs;
    } else if (arena && nowMs - last >= kAgainMs) {
        Ask(kCpu, kBoost);
        last = nowMs;
    } else if (!arena && was) {
        Ask(kCpu, g_asked[kCpu].load());
        Ask(kGpu, g_asked[kGpu].load());
    }
}

bool OnFrame(const void* game) {
    static guard::Site site("arena levels");
    static u64 looked = 0;
    static bool here = false;
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    const u64 now = static_cast<u64>(t.tv_sec) * 1000 + static_cast<u64>(t.tv_nsec) / 1000000;
    if (now - looked < kLookMs) return here;
    looked = now;
    u64 levels[profiler::kMaxLevels];
    const auto count = profiler::ReadLevels(site, reinterpret_cast<u64>(game), levels);
    here = evr::profile::OnlyArena(levels, count);
    g_inLobby.store(evr::profile::PlaceOf(levels, count) == evr::profile::kPlaceLobby, std::memory_order_relaxed);
    Tick(here, now);
    return here;
}

}  // namespace evr::quest::arena
