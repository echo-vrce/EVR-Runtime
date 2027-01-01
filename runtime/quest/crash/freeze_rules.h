// When the game counts as frozen, and which words of a stack are return addresses. Pure; crash/tests/test_freeze.cpp.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace evr::quest::freeze {

/// Fed with the count of game passes and a clock, from one thread.
class Watch {
public:
    static constexpr std::uint64_t kArmPasses = 600;  // the start loads for long: nothing counts before this many
    static constexpr std::uint64_t kStillMs = 8000;
    enum class Say { kNothing, kFrozen, kGoesOn };

    Say Look(std::uint64_t passes, std::uint64_t nowMs) {
        if (passes != passes_) {
            const bool was = said_;
            stoodMs_ = nowMs - sinceMs_;
            passes_ = passes, sinceMs_ = nowMs, said_ = false;
            return was ? Say::kGoesOn : Say::kNothing;
        }
        if (said_ || passes < kArmPasses || nowMs - sinceMs_ < kStillMs) return Say::kNothing;
        said_ = true;
        return Say::kFrozen;
    }
    std::uint64_t StoodMs() const { return stoodMs_; }  // after kGoesOn: how long it stood still

private:
    std::uint64_t passes_ = 0, sinceMs_ = 0, stoodMs_ = 0;
    bool said_ = false;
};

/// Whether an arm64 instruction word calls a function (bl, blr, blraa and its kin): the word before a return address.
inline constexpr bool IsCall(std::uint32_t w) {
    return (w & 0xfc000000u) == 0x94000000u || (w & 0xfffffc1fu) == 0xd63f0000u || (w & 0xfefff800u) == 0xd63f0800u;
}

/// /proc/<pid>/task/<tid>/syscall: "running", or "nr a0 .. a5 sp pc". False when it holds no sp and pc.
inline bool ParseSyscall(const char* s, long* nr, std::uint64_t* sp, std::uint64_t* pc) {
    if (s == nullptr || !((*s >= '0' && *s <= '9') || *s == '-')) return false;
    const bool minus = *s == '-';
    if (minus) ++s;
    long n = 0;
    while (*s >= '0' && *s <= '9') n = n * 10 + (*s++ - '0');
    *nr = minus ? -n : n;
    std::uint64_t v[8] = {};
    int k = 0;
    while (*s == ' ' && k < 8) {
        ++s;
        if (s[0] != '0' || s[1] != 'x') return false;
        s += 2;
        for (;; ++s) {
            const int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : -1;
            if (d < 0) break;
            v[k] = v[k] << 4 | static_cast<std::uint64_t>(d);
        }
        ++k;
    }
    if (k != 8 && k != 2) return false;  // -1: blocked outside a system call, only sp and pc
    *sp = v[k - 2], *pc = v[k - 1];
    return true;
}

/// For our log, which is what a player sends: from the report of all threads one line for each that matters. The first (the
/// game's), every one that runs, and those that wait inside the game's own code. `most` lines, `callers` places each.
inline std::vector<std::string> Brief(const std::string& report, std::size_t most = 12, int callers = 14) {
    std::vector<std::string> out;
    for (std::size_t at = 0; at < report.size() && out.size() < most;) {
        std::size_t end = report.find("\nthread ", at);
        end = end == std::string::npos ? report.size() : end + 1;
        const std::string part = report.substr(at, end - at);
        at = end;
        const std::size_t head = part.find('\n');
        if (!out.empty() && part.find(" (R) ") > head && part.find("    libr15+") == std::string::npos) continue;
        std::string line = part.substr(0, head);
        int n = 0;
        for (std::size_t p = head; p != std::string::npos && p + 5 < part.size() && n < callers; ++n) {
            const std::size_t e = part.find('\n', p + 1);
            line += (n == 0 ? " from " : " < ") + part.substr(p + 5, e == std::string::npos ? std::string::npos : e - p - 5);
            p = e;
        }
        out.push_back(line);
    }
    return out;
}

}  // namespace evr::quest::freeze
