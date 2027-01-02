// login/held_loss.h: a short network drop does not end the session. Pure logic, PC and Quest.
//
// When the login or matchmaker connection drops, Echo goes to "Service is unavailable" / "Matchmaker is unavailable" at once,
// from any state (CR15NetGame::ServiceConnectionLostCB). It then has a new connection within seconds, but never leaves that page:
// ServiceConnectionRestoredCB does not look at it. Players had to start the game again (seen in a test on 2026-12-29: new
// connection after 3 to 4 s). So the message about the loss waits here. When the connection is back in time the game never hears
// of it; otherwise it gets the message and shows its page as before. Tests: tests/login/test_held_loss.cpp.
#pragma once

#include <cstdint>
#include <optional>

namespace evr_login {

namespace tcp_event {  // payload: the connection's name, 8 bytes
inline constexpr std::uint64_t kRestored = 0xa71752b80a91d724, kLost = 0x2fb4554c643d9452, kFailed = 0x08e8fe5930d62d60;
}  // namespace tcp_event

class HeldLosses {
 public:
  static constexpr std::uint64_t kHoldMs = 60000;
  enum Which : int { kLogin, kMatchmaker, kNeither };
  enum class Do {
    kPass,      // the game gets the message
    kHold,      // a loss: it waits here
    kSwallow,   // about a connection whose loss waits here
    kBack,      // the connection is back in time; the game gets the message
  };
  struct Loss {
    void* self;
    std::uint64_t peer, name;
  };

  Do On(std::uint64_t symbol, Which which, int state, const Loss& loss, std::uint64_t nowMs) {
    if (which == kNeither) return Do::kPass;
    Held& h = held_[which];
    if (symbol == tcp_event::kRestored) {
      const bool was = h.on;
      h.on = false;
      return was ? Do::kBack : Do::kPass;
    }
    if (h.on) return Do::kSwallow;  // lost again, or one more try that failed: the first loss still counts
    if (symbol != tcp_event::kLost) return Do::kPass;
    // Before the login is through its answer would never come. In a match the game ends a search cleanly by itself.
    constexpr int kLoggedIn = 3, kInGame = 9;
    if (state < kLoggedIn || state > kInGame || (which == kMatchmaker && state == kInGame)) return Do::kPass;
    h = {true, nowMs, loss};
    return Do::kHold;
  }

  /// A loss that waited long enough: the game gets it now.
  std::optional<Loss> Due(std::uint64_t nowMs, std::uint64_t holdMs = kHoldMs) {
    for (Held& h : held_)
      if (h.on && nowMs - h.since >= holdMs) {
        h.on = false;
        return h.loss;
      }
    return std::nullopt;
  }

 private:
  struct Held {
    bool on = false;
    std::uint64_t since = 0;
    Loss loss{};
  };
  Held held_[2];
};

}  // namespace evr_login
