// When the game counts as frozen, and which words of a stack are return addresses. Pure; crash/tests/test_freeze.cpp.
#pragma once

#include <cstdint>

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

}  // namespace evr::quest::freeze
