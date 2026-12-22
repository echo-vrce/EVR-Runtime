// When the Christmas lobby may load. Pure logic (tests/test_maps.cpp).
#pragma once

#include <cstdio>
#include <string>

#include "maps/gpu_guard_rules.h"

namespace evr::quest::maps {

// pack.json "season": {"from":"MM-DD","to":"MM-DD"}, both days in it, over New Year when `to` is before `from`.
// Empty from and to: always. A day that cannot be read: never.
inline bool InSeason(const std::string& from, const std::string& to, int month, int day) {
    if (from.empty() && to.empty()) return true;
    const auto read = [](const std::string& s, int* out) {
        int m = 0, d = 0, used = 0;
        if (std::sscanf(s.c_str(), "%2d-%2d%n", &m, &d, &used) != 2 || used != static_cast<int>(s.size())) return false;
        if (m < 1 || m > 12 || d < 1 || d > 31) return false;
        *out = m * 100 + d;
        return true;
    };
    int a = 0, b = 0;
    if (!read(from, &a) || !read(to, &b)) return false;
    const int now = month * 100 + day;
    return a <= b ? now >= a && now <= b : now >= a || now <= b;
}

// PC turns the Christmas lobby off after it lost the graphics device (runtime/src/maps/gpu_guard_rules.h). A headset
// gives no such error: the game just dies, or hangs until it is killed. So the load is noted before it starts and the
// note removed once the lobby has run for a while; a note still there at the next start means the game died in it. The
// first time may be the player closing the game, so it takes two in a row. The file is PC's, with two more fields.
struct Trial {
    evr_maps::GpuGuard guard;
    std::string loading;  // the lobby (its key) that was loading when the game was last seen
    int deaths = 0;       // in a row
};
constexpr int kDeathsToStop = 2;

inline Trial ReadTrial(const std::string& text) {
    Trial t;
    t.guard = evr_maps::ReadGpuGuard(text);
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_object()) return t;
    if (const auto it = j.find("loading"); it != j.end() && it->is_string()) t.loading = it->get<std::string>();
    if (const auto it = j.find("deaths"); it != j.end() && it->is_number_unsigned()) t.deaths = static_cast<int>(it->get<unsigned>() % 100);
    return t;
}
inline std::string WriteTrial(const Trial& t) {
    nlohmann::json j = nlohmann::json::object();
    j["christmas_off_for"] = t.guard.off_for;
    j["reason"] = t.guard.reason;
    j["loading"] = t.loading;
    j["deaths"] = t.deaths;
    return j.dump(1) + "\n";
}

// At a start, with the lobby `key` installed.
inline Trial AtStart(Trial t, const std::string& key) {
    if (t.loading.empty()) return t;
    if (t.loading != key) t.deaths = 0;  // another lobby: this one starts clean
    else if (++t.deaths >= kDeathsToStop) {
        t.guard = evr_maps::AfterDeviceLost(t.guard, true, key, "the game died in it " + std::to_string(t.deaths) + " times in a row");
        t.deaths = 0;
    }
    t.loading.clear();
    return t;
}
inline Trial BeforeLoad(Trial t, const std::string& key) {
    t.loading = key;
    return t;
}
inline Trial Survived(Trial t) {
    t.loading.clear();
    t.deaths = 0;
    return t;
}
// Another lobby is about to load though the Christmas one was never seen loaded (left at once): the game lives, so it did
// not die in it. Earlier deaths still count.
inline Trial LeftEarly(Trial t) {
    t.loading.clear();
    return t;
}

// The Christmas lobby needs about 190 MB more than the normal one (README.md, from its data). With less than this free
// before it loads, Android would close the game: the normal lobby then. 0: not known, no reason to say no.
constexpr unsigned long kLeastFreeMb = 400;
inline unsigned long FreeMb(const std::string& meminfo) {
    const std::size_t at = meminfo.find("MemAvailable:");
    unsigned long kb = 0;
    if (at == std::string::npos || std::sscanf(meminfo.c_str() + at, "MemAvailable: %lu kB", &kb) != 1) return 0;
    return kb / 1024;
}
inline bool RoomForChristmas(unsigned long freeMb) { return freeMb == 0 || freeMb >= kLeastFreeMb; }

}  // namespace evr::quest::maps
