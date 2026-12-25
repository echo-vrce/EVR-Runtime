// When the game may start after Android was asked for its permissions. Pure.
#pragma once

#include <cstdint>

namespace evr::quest::permissions {

struct Now {
    bool allGranted = false;
    int asking = -1;       // Activity's own "a request is open": 0 no, 1 yes, -1 it cannot be read
    bool resumed = false;  // the game's window is in front, not Android's question
};

/// One question, looked at a few times a second. An answer of any kind starts the game: without a microphone or storage it
/// still runs, and a player who said no is not asked again before the next start.
class Wait {
public:
    static constexpr std::uint64_t kSettledMs = 800, kNoQuestionMs = 60000;

    /// True once: start the game.
    bool Done(const Now& n, std::uint64_t ms) {
        if (first_ == 0) first_ = ms;
        if (!n.resumed) {
            covered_ = covered_ || seen_;
            back_ = 0;
            return false;
        }
        seen_ = true;
        if (n.allGranted || n.asking == 0) return true;
        if (n.asking == 1) return false;
        // Android says nothing: the question was over the game and is gone, or there never was one.
        if (covered_) {
            if (back_ == 0) back_ = ms;
            return ms - back_ >= kSettledMs;
        }
        return ms - first_ >= kNoQuestionMs;
    }

private:
    std::uint64_t first_ = 0, back_ = 0;
    bool seen_ = false, covered_ = false;
};

}  // namespace evr::quest::permissions
