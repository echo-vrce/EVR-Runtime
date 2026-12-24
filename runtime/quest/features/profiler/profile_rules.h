// The profiler's rules: which cause a slow frame gets, how the VrApi line and the game's log formats are read, and what
// the report says. Pure logic: no system call, no game type, the same on PC and Quest.
//
// One frame ("pass") = one turn of the game's RunLoop. All times are microseconds unless the name says otherwise.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace evr::profile {

// ---- causes ----
// In the order in which a slow frame's lost time is handed out: what was measured directly comes first, what is only the
// remainder comes last.
enum Cause : int {
    kPipeline,    // the driver compiled a shader pipeline (Echo holds a busy lock meanwhile: every render thread waits)
    kOurs,        // this runtime's own work on the game thread
    kFileRead,    // the game thread read files
    kLogging,     // the game wrote its own log on the game thread
    kGpuWait,     // the game thread waited for the GPU (fence, timer query), or the frame waited and the GPU was full
    kPreempted,   // the game thread was ready but had no core
    kPageFault,   // the game thread was blocked and took major page faults (memory read back from storage)
    kLevelLoad,   // the rest, while a level was loading
    kPlayerJoin,  // the rest, within two seconds of a player joining or leaving
    kLowClock,    // the part of the game's CPU time that a full clock would have saved
    kGameCpu,     // the game thread's own work
    kThreadWait,  // the game thread was blocked and nothing above explains it (another thread, a lock)
    kDisplay,     // the frame was ready in time, but the display or compositor held it
    kCauseCount
};

inline const char* CauseName(int c) {
    static const char* const k[kCauseCount] = {"shader-compile", "evr-runtime", "file-read",   "game-log",  "gpu",
                                               "no-core",        "page-fault",  "level-load",  "player-join", "low-clock",
                                               "game-cpu",       "thread-wait", "display-wait"};
    return c >= 0 && c < kCauseCount ? k[c] : "?";
}
inline const char* CauseText(int c) {
    static const char* const k[kCauseCount] = {
        "shader pipelines were compiled",
        "EVR-Runtime's own work",
        "the game thread read files",
        "the game wrote its own log",
        "waiting for the GPU",
        "the game thread was ready but got no CPU core",
        "memory came back from storage (page faults)",
        "a level was loading",
        "a player joined or left",
        "the CPU clock was below its maximum",
        "the game thread's own work",
        "the game thread waited for another thread",
        "the display or compositor held the frame"};
    return c >= 0 && c < kCauseCount ? k[c] : "?";
}

struct Pass {
    std::uint64_t start = 0;       // monotonic
    std::uint32_t dur = 0;         // start of this pass to start of the next
    std::uint32_t cpu = 0;         // the game thread's CPU time
    std::uint32_t runq = 0;        // the game thread ready, waiting for a core
    std::uint32_t vrWait = 0;      // the game thread inside vrapi_WaitFrame
    std::uint32_t vrOther = 0;     // vrapi_WaitFrame on another thread
    std::uint32_t gpuWait = 0;     // the game thread inside vkWaitForFences / vkGetQueryPoolResults / vrapi submit
    std::uint32_t gpuOther = 0;    // the same waits on other threads (the render thread)
    std::uint32_t pipeGame = 0;    // pipelines compiled on the game thread
    std::uint32_t pipeOther = 0;   // ... on other threads (they hold the lock the game thread needs)
    std::uint32_t read = 0;        // file reads on the game thread
    std::uint32_t log = 0;         // the game's own log on the game thread
    std::uint32_t ours = 0;        // EVR-Runtime on the game thread
    std::uint16_t pipes = 0;       // pipelines made, any thread
    std::uint16_t faults = 0;      // the game thread's major page faults
    std::uint16_t logLines = 0;    // the game's log lines, any thread
    std::uint8_t core = 0;         // the core the pass started on
    std::uint8_t oursWorst = 0;    // the feature that took longest (Feature)
};

struct Context {
    std::uint32_t period = 13889;  // one display refresh
    float appGpuMs = -1;           // from the VrApi line; < 0 = unknown
    float clockRatio = 1;          // the game thread's core: clock now / maximum; 1 = full or unknown
    bool levelLoading = false;
    bool playerChange = false;     // a join or a leave within the last two seconds
};

using Lost = std::array<std::uint32_t, kCauseCount>;

/// Time over one refresh, 0 when the frame was on time (10 % grace: the passes jitter around the refresh).
inline std::uint32_t LostTime(const Pass& p, std::uint32_t period) {
    return p.dur > period + period / 10 ? p.dur - period : 0;
}

/// Hands the lost time of one slow frame to its causes. The sum is always exactly LostTime.
inline Lost Attribute(const Pass& p, const Context& c) {
    Lost out{};
    const std::uint32_t lost = LostTime(p, c.period);
    if (lost == 0) return out;
    std::uint32_t left = lost;
    const auto give = [&](Cause k, std::uint64_t us) {
        const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::uint64_t>(us, left));
        out[k] += n;
        left -= n;
    };
    const std::uint32_t busy = p.dur > p.vrWait ? p.dur - p.vrWait : 0;
    give(kPipeline, std::max(p.pipeGame, p.pipeOther));
    give(kOurs, p.ours);
    give(kFileRead, p.read);
    give(kLogging, p.log);
    const bool gpuFull = c.appGpuMs >= 0 && c.appGpuMs * 1000.f >= 0.85f * static_cast<float>(c.period);
    if (busy <= c.period) {
        // The game's own part fitted into one refresh: the wait for the next frame made it late.
        give(gpuFull ? kGpuWait : kDisplay, left);
        return out;
    }
    give(kGpuWait, p.gpuWait);
    give(kPreempted, p.runq);
    // What is left of the busy part: CPU time, or blocked for a reason not seen above.
    const std::uint64_t seen = static_cast<std::uint64_t>(p.cpu) + p.runq + p.gpuWait + p.pipeGame + p.read;
    const std::uint32_t blocked = busy > seen ? static_cast<std::uint32_t>(busy - seen) : 0;
    give(kGpuWait, std::min(blocked, p.gpuOther));  // blocked while the render thread waited for the GPU
    if (p.faults > 0) give(kPageFault, blocked);
    // Blocked while another thread waited for the next frame: as if the game thread had waited itself.
    else give(gpuFull ? kGpuWait : kDisplay, std::min(blocked > p.gpuOther ? blocked - p.gpuOther : 0, p.vrOther));
    if (c.levelLoading) give(kLevelLoad, left);
    if (c.playerChange) give(kPlayerJoin, left);
    if (c.clockRatio > 0 && c.clockRatio < 0.95f) give(kLowClock, static_cast<std::uint64_t>(p.cpu * (1 - c.clockRatio)));
    // Blocked and working time share the remainder by their size.
    if (left > 0) {
        const std::uint64_t rest = left, all = static_cast<std::uint64_t>(p.cpu) + (p.faults ? 0 : blocked);
        if (all > 0 && p.faults == 0) give(kThreadWait, rest * blocked / all);
        give(kGameCpu, left);
    }
    return out;
}

inline int Worst(const Lost& l) {
    return static_cast<int>(std::max_element(l.begin(), l.end()) - l.begin());
}

// ---- the refresh rate, until the VrApi line gives it ----
/// The median pass length snapped to a refresh rate the headsets have; `keep` when it fits none.
inline std::uint32_t PeriodFrom(std::vector<std::uint32_t> durs, std::uint32_t keep) {
    if (durs.size() < 30) return keep;
    std::nth_element(durs.begin(), durs.begin() + durs.size() / 4, durs.end());
    const double hz = 1e6 / std::max<std::uint32_t>(1, durs[durs.size() / 4]);
    for (int r : {60, 72, 80, 90, 96, 120})
        if (hz > r * 0.97 && hz < r * 1.03) return 1000000u / static_cast<std::uint32_t>(r);
    return keep;
}

// ---- the VrApi line (Meta's runtime writes one a second in the game's own process) ----
struct VrApi {
    int fps = -1, hz = -1, stale = -1, cpuLevel = -1, gpuLevel = -1, cpuMhz = -1, gpuMhz = -1, freeMb = -1;
    float app = -1, tempC = -1, gpu = -1, cpu = -1, worstCpu = -1, timewarp = -1;
    int powerSave = -1;
};
/// False when `line` is not a VrApi statistics line. A field that is missing keeps -1.
inline bool ParseVrApi(const char* line, VrApi* out) {
    const char* p = std::strstr(line, "FPS=");
    if (p == nullptr || std::strstr(line, "App=") == nullptr) return false;
    VrApi v;
    if (std::sscanf(p, "FPS=%d/%d", &v.fps, &v.hz) != 2) return false;
    const auto at = [&](const char* key) -> const char* {
        const char* f = std::strstr(p, key);
        return f == nullptr ? nullptr : f + std::strlen(key);
    };
    if (const char* f = at(",Stale=")) v.stale = std::atoi(f);
    if (const char* f = at("/GPU=")) std::sscanf(f, "%d/%d,%d/%dMHz", &v.cpuLevel, &v.gpuLevel, &v.cpuMhz, &v.gpuMhz);
    if (const char* f = at("Free=")) v.freeMb = std::atoi(f);
    if (const char* f = at("PLS=")) v.powerSave = std::atoi(f);
    if (const char* f = at(",Temp=")) v.tempC = static_cast<float>(std::atof(f));
    if (const char* f = at(",TW=")) v.timewarp = static_cast<float>(std::atof(f));
    if (const char* f = at(",App=")) v.app = static_cast<float>(std::atof(f));
    if (const char* f = at("GPU%=")) v.gpu = static_cast<float>(std::atof(f));
    if (const char* f = at("CPU%=")) std::sscanf(f, "%f(W%f)", &v.cpu, &v.worstCpu);
    *out = v;
    return true;
}

// ---- the game's log, by its format string only: the values (names, ids) are never looked at ----
enum class LogKind : std::uint8_t { kOther, kLevelLoad, kLevelLoaded, kLevelUnload, kJoin, kLeave, kTexture, kItem, kNodeError };
inline LogKind ClassifyLog(const char* f) {
    const auto has = [f](const char* s) { return std::strstr(f, s) != nullptr; };
    if (has("[LEVELLOAD]")) {
        if (has("] Loading level") || has("] Loading dynamic level")) return LogKind::kLevelLoad;
        if (has("Finished loading")) return LogKind::kLevelLoaded;
        if (has("] Unloading")) return LogKind::kLevelUnload;
        return LogKind::kOther;
    }
    if (has("[NET SOCIAL] User %s joined") || has("add entrant accepted for")) return LogKind::kJoin;
    if (has("[NETGAME] User '%s' disconnected") || has("removing entrant in slot")) return LogKind::kLeave;
    if (has("[DynLoadTexture]")) return LogKind::kTexture;
    if (has("[NETGAME] Load and apply") || has("Applying loadout items")) return LogKind::kItem;
    if (has("Scriptnode") || has("can't find")) return LogKind::kNodeError;
    return LogKind::kOther;
}

// ---- where the player is ----
enum Place : int { kPlaceNone, kPlaceMenu, kPlaceLobby, kPlaceArena, kPlaceCombat, kPlaceOther };
inline const char* PlaceName(int p) {
    static const char* const k[] = {"start", "menu", "lobby", "arena", "combat", "other"};
    return p >= 0 && p <= kPlaceOther ? k[p] : "?";
}
/// From the symbols of the loaded levels. A map wins over the lobby, the lobby over the menu.
inline Place PlaceOf(const std::uint64_t* levels, std::size_t n) {
    static constexpr std::uint64_t kLobby[] = {0x5763ceff4e96bc48, 0xd09afd15b1c75c04, 0x05361c73bb73db19,
                                               0xcb9977f7fc2b4526, 0x6daa00a6d33d44b7, 0xcb9967f7f220453e};
    static constexpr std::uint64_t kCombat[] = {0x43e2da7914642604, 0x42670f2bed45703c, 0xdf5ca7b7dfa383d4,
                                                0x43e2da7a0c623a19};
    static constexpr std::uint64_t kArena[] = {0x576ed3f8428ebc4b, 0x7691d78d414c5701, 0x576ed3f8428ebc48,
                                               0x3f20b99c97955721};
    static constexpr std::uint64_t kMenu = 0xac360e41e4ede056;
    bool lobby = false, menu = false;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::uint64_t v : kCombat) if (levels[i] == v) return kPlaceCombat;
        for (std::uint64_t v : kArena) if (levels[i] == v) return kPlaceArena;
        for (std::uint64_t v : kLobby) lobby = lobby || levels[i] == v;
        menu = menu || levels[i] == kMenu;
    }
    return lobby ? kPlaceLobby : menu ? kPlaceMenu : n == 0 ? kPlaceNone : kPlaceOther;
}
/// In Echo Arena, and no lobby is being left or already loading beside it.
inline bool OnlyArena(const std::uint64_t* levels, std::size_t n) {
    if (PlaceOf(levels, n) != kPlaceArena) return false;
    for (std::size_t i = 0; i < n; ++i)
        if (PlaceOf(levels + i, 1) == kPlaceLobby) return false;
    return true;
}

// ---- the report ----
struct Stall {
    double at = 0;  // seconds since the start
    std::uint32_t ms = 0;
    int cause = 0;
};
/// One stay in one place: "lobby 1", "menu 2", ...
struct Phase {
    int place = kPlaceNone, number = 1;
    double from = 0;
    std::uint64_t time = 0, frames = 0, late = 0;
    std::array<std::uint64_t, kCauseCount> lost{};
    std::uint64_t pipes = 0, pipeTime = 0;
    std::vector<Stall> worst;  // the longest, longest first

    void Add(const Pass& p, const Lost& l, double at) {
        ++frames;
        time += p.dur;
        pipes += p.pipes;
        pipeTime += std::max(p.pipeGame, p.pipeOther);
        std::uint32_t sum = 0;
        for (int i = 0; i < kCauseCount; ++i) lost[i] += l[i], sum += l[i];
        if (sum == 0) return;
        ++late;
        const Stall s{at, p.dur / 1000, Worst(l)};
        if (worst.size() < 8 || s.ms > worst.back().ms) {
            worst.insert(std::upper_bound(worst.begin(), worst.end(), s, [](const Stall& a, const Stall& b) { return a.ms > b.ms; }), s);
            if (worst.size() > 8) worst.pop_back();
        }
    }
    std::uint64_t LostSum() const {
        std::uint64_t s = 0;
        for (std::uint64_t v : lost) s += v;
        return s;
    }
};

/// Causes by lost time, most first; those without any are left out.
inline std::vector<int> Ranked(const std::array<std::uint64_t, kCauseCount>& lost) {
    std::vector<int> r;
    for (int i = 0; i < kCauseCount; ++i)
        if (lost[i] > 0) r.push_back(i);
    std::stable_sort(r.begin(), r.end(), [&](int a, int b) { return lost[a] > lost[b]; });
    return r;
}

inline std::string PhaseText(const Phase& p) {
    char b[256];
    const double s = static_cast<double>(p.time) / 1e6;
    std::snprintf(b, sizeof b, "%s %d, from %.0f s, %.0f s long: %.1f FPS on average, %llu of %llu frames late\n",
                  PlaceName(p.place), p.number, p.from, s, s > 0 ? static_cast<double>(p.frames) / s : 0.0,
                  static_cast<unsigned long long>(p.late), static_cast<unsigned long long>(p.frames));
    std::string t = b;
    const double all = static_cast<double>(std::max<std::uint64_t>(1, p.LostSum()));
    int n = 0;
    for (int c : Ranked(p.lost)) {
        std::snprintf(b, sizeof b, "  %d. %5.1f %%  %8.0f ms  %s (%s)\n", ++n, 100.0 * static_cast<double>(p.lost[c]) / all,
                      static_cast<double>(p.lost[c]) / 1000, CauseText(c), CauseName(c));
        t += b;
    }
    if (p.pipes > 0) {
        std::snprintf(b, sizeof b, "  shader pipelines made: %llu in %.0f ms\n", static_cast<unsigned long long>(p.pipes),
                      static_cast<double>(p.pipeTime) / 1000);
        t += b;
    }
    if (!p.worst.empty()) {
        t += "  longest frames:";
        for (const Stall& w : p.worst) {
            std::snprintf(b, sizeof b, " %u ms at %.1f s (%s);", w.ms, w.at, CauseName(w.cause));
            t += b;
        }
        t.back() = '\n';
    }
    return t;
}

}  // namespace evr::profile
