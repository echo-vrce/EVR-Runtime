// The profiler's stopwatch for this runtime's own work. Header-only, so a feature or the platform layer can time itself
// without linking the profiler. With the profiler off each call is one relaxed load.
#pragma once

#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>

namespace evr::quest::profiler {

/// Whose work: the features' OnFrame calls in the order of game/game.cpp, then hooks, then background work.
enum Part : int {
    kFriends, kParty, kUpdates, kEarlyquit, kInvite, kUiText, kRegions, kVeilnet, kCdn, kStation, kMaps, kCombat, kLogin, kSharpmenu,
    kActors, kFriendsPanel, kChangeConfig,
    kProfiler, kEvents, kTexts, kLogLines, kHttp, kHash, kPartCount
};
inline const char* PartName(int p) {
    static const char* const k[kPartCount] = {"friends", "party", "updates", "earlyquit", "invite", "uitext", "regions",
                                              "veilnet", "cdn", "station", "maps", "combat", "login", "sharpmenu",
                                              "actors", "friendspanel", "changeconfig", "profiler", "events",
                                              "texts", "log-lines", "http", "hash"};
    return p >= 0 && p < kPartCount ? k[p] : "?";
}

struct Clock {
    std::atomic<std::uint64_t> ns{0}, calls{0}, worst{0};
};
inline std::atomic<bool> g_on{false};
inline std::atomic<int> g_gameTid{0};
inline Clock g_parts[kPartCount];
inline std::atomic<std::uint64_t> g_gameNs{0};  // ours on the game thread since the last pass
inline std::atomic<bool> g_inFrame{false};      // inside the OnFrame calls: they are timed as a whole
inline std::uint64_t g_lap = 0;                 // game thread only

inline std::uint64_t Now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<std::uint64_t>(t.tv_sec) * 1000000000ull + static_cast<std::uint64_t>(t.tv_nsec);
}
inline void Add(int part, std::uint64_t ns) {
    Clock& c = g_parts[part];
    c.ns.fetch_add(ns, std::memory_order_relaxed);
    c.calls.fetch_add(1, std::memory_order_relaxed);
    if (ns > c.worst.load(std::memory_order_relaxed)) c.worst.store(ns, std::memory_order_relaxed);
}
/// After each feature's OnFrame: the time since the last Lap (or since BeginPass) is that feature's.
inline void Lap(int part) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    const std::uint64_t now = Now();
    Add(part, now - g_lap);
    g_gameNs.fetch_add(now - g_lap, std::memory_order_relaxed);
    g_lap = now;
}
/// Times a block of ours on any thread.
class Scope {
public:
    explicit Scope(int part) : part_(part), t_(g_on.load(std::memory_order_relaxed) ? Now() : 0) {}
    ~Scope() { Stop(); }
    /// Before handing over to the game's own function.
    void Stop() {
        if (t_ == 0) return;
        const std::uint64_t ns = Now() - t_;
        t_ = 0;
        Add(part_, ns);
        if (!g_inFrame.load(std::memory_order_relaxed) && gettid() == g_gameTid.load(std::memory_order_relaxed))
            g_gameNs.fetch_add(ns, std::memory_order_relaxed);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    int part_;
    std::uint64_t t_;
};

}  // namespace evr::quest::profiler
