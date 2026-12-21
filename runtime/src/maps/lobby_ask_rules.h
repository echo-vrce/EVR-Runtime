// maps/lobby_ask_rules.h: which game server the client is joining, and the question it asks there before the lobby
// loads: may I have the Christmas lobby? Pure logic (tests/maps/test_lobby_ask.cpp); the sockets are in lobby_ask_pc.cpp.
//
// The packet is VeilNet's 16 bytes (EchoRustServer veilnet.rs LOBBY_ASK / LOBBY_ANSWER): "ECVL", a type byte, a byte of
// wishes or grants, 2 zero bytes, the asker's token (u32) and "VEIL". A server that cannot host the lobby, or has never
// heard of the question, does not say yes, and the stock lobby loads.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>

namespace evr_maps {

inline constexpr std::uint64_t kLobbyLevel = 0xd09afd15b1c75c04ull;  // mpl_lobby_b2
/// The levels the lobby loads inside it, just after it: its arena and combat wings. They go with the lobby's own.
constexpr bool IsLobbyWing(std::uint64_t level) {
  return level == 0x6daa00a6d33d44b7ull /* mpl_lobby_b_arena */ || level == 0xcb9977f7fc2b4526ull /* mpl_lobby_b_combat */;
}
inline constexpr std::uint8_t kWantChristmas = 1;

using AskPacket = std::array<std::uint8_t, 16>;
inline constexpr std::uint32_t kAskMagic = 0x4c564345, kAskMagic2 = 0x4c494556;  // "ECVL", "VEIL"

inline AskPacket MakeAsk(std::uint32_t token, std::uint8_t want) {
  AskPacket p{};
  std::memcpy(&p[0], &kAskMagic, 4);
  p[4] = 'X';
  p[5] = want;
  std::memcpy(&p[8], &token, 4);
  std::memcpy(&p[12], &kAskMagic2, 4);
  return p;
}

/// What the server grants, if `data` answers the ask with `token`.
inline std::optional<std::uint8_t> ReadAnswer(const void* data, std::size_t size, std::uint32_t token) {
  AskPacket p;
  if (size != p.size()) return std::nullopt;
  std::memcpy(p.data(), data, p.size());
  AskPacket want = MakeAsk(token, p[5]);
  want[4] = 'Y';
  if (p != want) return std::nullopt;
  return p[5];
}

/// The game's server pings go to every server in the region: they are no sign of joining one.
inline bool IsServerPing(const void* data, std::size_t size) {
  constexpr std::uint64_t kPing = 0x997279de065a03b0ull;
  std::uint64_t type = 0;
  if (size != 16) return false;
  std::memcpy(&type, data, 8);
  return type == kPing;
}

/// The server being joined: the one the game began to talk to last, while it still does. The previous match's server
/// can get a few more packets after that; a server the game comes back to after a pause counts as begun again.
class JoinTracker {
 public:
  static constexpr std::uint64_t kQuietMs = 1000;  // this long without a packet: the talk is over
  static constexpr std::uint64_t kFreshMs = 3000;

  void OnSend(std::uint64_t endpoint, std::uint64_t now) {
    Talk* slot = &talks_[0];
    for (Talk& t : talks_) {
      if (t.endpoint == endpoint) {
        if (now - t.last > kQuietMs) t.began = ++order_;
        t.last = now;
        return;
      }
      if (t.last < slot->last) slot = &t;
    }
    *slot = {endpoint, ++order_, now};
  }

  /// 0: none.
  std::uint64_t Joining(std::uint64_t now) const {
    const Talk* best = nullptr;
    for (const Talk& t : talks_)
      if (t.endpoint != 0 && now - t.last <= kFreshMs && (best == nullptr || t.began > best->began)) best = &t;
    return best != nullptr ? best->endpoint : 0;
  }

 private:
  struct Talk {
    std::uint64_t endpoint = 0, began = 0, last = 0;
  };
  std::array<Talk, 8> talks_{};
  std::uint64_t order_ = 0;
};

}  // namespace evr_maps
