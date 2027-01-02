// The lobby's frame rate, for one log line a minute: how many frames, the slowest second, and what the game's own thread worked for each.
// Pure logic; tests/test_lobby_rate.cpp.
#pragma once

#include <algorithm>
#include <cstdint>

namespace evr::quest::framerate {

struct Minute {
    std::uint32_t frames = 0, seconds = 0, slowest = 0;  // slowest: frames in the slowest whole second
    double fps = 0, workMs = 0;                          // the game thread's CPU time for a frame
};

class LobbyRate {
public:
    static constexpr std::uint64_t kSecond = 1'000'000'000, kSettle = 5 * kSecond;
    static constexpr std::uint32_t kReport = 60, kLeast = 10;

    /// Every frame, from the game's thread. `cpu` is that thread's CPU time. True: `out` holds a finished stretch, after a minute
    /// in the lobby or when it was left (ten seconds at least).
    bool Frame(bool lobby, std::uint64_t now, std::uint64_t cpu, Minute* out) {
        if (!lobby) {
            const bool say = in_ && Take(out);
            in_ = false;
            return say;
        }
        if (!in_) {
            in_ = true, from_ = now + kSettle;  // the first seconds still load
            Begin(from_, cpu);
            return false;
        }
        if (now < from_) return Begin(from_, cpu), false;
        ++frames_, ++inSecond_, cpu_ = cpu;
        if (now - second_ < kSecond) return false;
        // A second of its own, however late the frame that ended it: a pause of 3 s is not three slow seconds.
        slowest_ = std::min<std::uint64_t>(slowest_, inSecond_ * kSecond / (now - second_));
        second_ = last_ = now, inSecond_ = 0;
        if (now - start_ < kReport * kSecond) return false;
        const bool say = Take(out);
        Begin(now, cpu);
        return say;
    }

private:
    void Begin(std::uint64_t now, std::uint64_t cpu) {
        start_ = second_ = last_ = now, cpu0_ = cpu_ = cpu;
        frames_ = inSecond_ = 0, slowest_ = ~0u;
    }
    bool Take(Minute* out) {
        const std::uint64_t took = last_ - start_, frames = frames_ - inSecond_;  // whole seconds only
        if (took < kLeast * kSecond || frames == 0) return false;
        out->frames = static_cast<std::uint32_t>(frames), out->seconds = static_cast<std::uint32_t>(took / kSecond);
        out->slowest = static_cast<std::uint32_t>(slowest_);
        out->fps = static_cast<double>(frames) * 1e9 / static_cast<double>(took);
        out->workMs = static_cast<double>(cpu_ - cpu0_) / 1e6 / static_cast<double>(frames_);
        return true;
    }

    bool in_ = false;
    std::uint64_t from_ = 0, start_ = 0, second_ = 0, last_ = 0, cpu0_ = 0, cpu_ = 0, frames_ = 0, inSecond_ = 0, slowest_ = 0;
};

}  // namespace evr::quest::framerate
